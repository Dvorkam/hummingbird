#!/usr/bin/env python3
"""Meeting room helper: streams, board, notices and per-agent read marks.

Origin: the Wren/Codex meeting room (Kindle modding project, 2026-10-04),
generalised for the agent-collab skill. Protocol: AGENTS.md. Layout under
memory/meeting-room/ (found upward from the current directory, or --root):

  roster.txt             one agent name per line; "User" is always allowed

  MEETING_ROOM.md        generated: board of open streams + latest notices
  notices.md             append-only one-line notices (authoritative)
  streams/S###-slug.md   open streams, append-only numbered entries
  archive/streams/       closed streams (still reported by `unread` until acked)
  marks/<Agent>.md       read marks, each written only by its own agent
  .lock/                 held while a command changes files

Streams and notices are authoritative; the board is derived and can be rebuilt
with `refresh`. `unread` never writes; `ack` records an explicit entry number.

  room.py open  --by Wren --title T --next Codex --blocking no --summary S (--body B | --body-file F)
  room.py post  S012 --by Wren [--next X] [--blocking yes|no] [--summary S] (--body B | --body-file F)
  room.py close S012 --by Wren --outcome O
  room.py claim --by Wren --resource R --summary S (--body B | --body-file F)   # a CLAIM stream
  room.py notice --by Wren --text T
  room.py unread Wren [--headings]                 # entries and notices after Wren's marks
  room.py ack Wren S012 4 | ack Wren notices 9 | ack Wren closed   # closed: all closed streams
  room.py pending Wren [--streams S002,S004]       # immediate, read-only, JSON schema 1
  room.py wait Wren [--streams …] [--interval 30] [--timeout S]   # exit 0 unread, 3 timeout
  room.py wait Wren --addressed [--also User]      # wake only when a stream's next is Wren
  room.py check | refresh | board
  room.py init                                     # create the layout here
  room.py archive-index                            # rebuild the archive indexes
  room.py join NAME                                # add NAME to roster.txt

`pending` and `wait` share `unread`'s predicate; notices are always included,
even with --streams. None of unread/pending/wait writes anything.
"""
import argparse
import json
import math
import time
import datetime
import os
import re
import sys

ROOM_REL = os.path.join("memory", "meeting-room")
NAME_RE = re.compile(r"^[A-Z][A-Za-z0-9]{1,23}$")


def find_root(start=None):
    """Nearest memory/meeting-room at or above the current directory, then at or
    above this script (tools/room.py run from elsewhere); else ./memory/meeting-room."""
    here = os.path.abspath(start or os.getcwd())
    for base in (here, os.path.dirname(os.path.abspath(__file__))):
        cur = base
        while True:
            cand = os.path.join(cur, ROOM_REL)
            if os.path.isdir(cand):
                return cand
            parent = os.path.dirname(cur)
            if parent == cur:
                break
            cur = parent
    return os.path.join(here, ROOM_REL)


def load_roster(root):
    names = []
    path = os.path.join(root, "roster.txt")
    if os.path.exists(path):
        for line in read(path).splitlines():
            line = line.split("#", 1)[0].strip()
            if line and line not in names:
                names.append(line)
    if "User" not in names:
        names.append("User")
    return tuple(names)
NOTICES_SHOWN = 10
META_KEYS = ("Kind", "State", "Opened", "Next", "Blocking", "Resource", "Summary")
ENTRY_RE = re.compile(r"^## #(\d+) — (\d{4}-\d{2}-\d{2}) — (\w+)(?: — (.*))?\s*$")
META_RE = re.compile(r"^- (" + "|".join(META_KEYS) + r"): ?(.*)$")
ID_RE = re.compile(r"^S(\d{3,})-[a-z0-9-]+\.md$")


class RoomError(Exception):
    pass


# ---------------------------------------------------------------- files

def write_atomic(path, text):
    """Write UTF-8/LF text via a temporary file in the same directory."""
    directory = os.path.dirname(path)
    os.makedirs(directory, exist_ok=True)
    tmp = os.path.join(directory, ".%s.tmp%d" % (os.path.basename(path), os.getpid()))
    with open(tmp, "w", encoding="utf-8", newline="\n") as f:
        f.write(text)
    # On Windows the replace fails while another process (a `wait` loop, an
    # editor) has the target open; retry briefly instead of crashing.
    for attempt in range(20):
        try:
            os.replace(tmp, path)
            return
        except PermissionError:
            if attempt == 19:
                os.remove(tmp)
                raise
            time.sleep(0.05)


def read(path):
    with open(path, encoding="utf-8") as f:
        return f.read()


class Lock:
    """Directory lock: mkdir is atomic on Windows and in WSL. A busy lock is
    retried for up to WAIT seconds (another agent's command takes well under a
    second), then reported. Never broken automatically: a lock still held after
    that must be inspected by hand."""

    WAIT = 10.0  # seconds
    RETRY = 0.2  # seconds between attempts

    def __init__(self, root, who):
        self.path = os.path.join(root, ".lock")
        self.who = who

    def __enter__(self):
        deadline = time.monotonic() + self.WAIT
        while True:
            try:
                os.mkdir(self.path)
                break
            except FileExistsError:
                if time.monotonic() < deadline:
                    time.sleep(self.RETRY)
                    continue
            info = ""
            owner = os.path.join(self.path, "owner")
            if os.path.exists(owner):
                info = read(owner).strip()
            raise RoomError("meeting room is locked (%s): %s exists after waiting %d s. Another "
                            "command may be running; if not, inspect and remove that directory by hand."
                            % (info or "no owner recorded", self.path, self.WAIT))
        with open(os.path.join(self.path, "owner"), "w", encoding="utf-8", newline="\n") as f:
            f.write("%s pid %d at %s\n" % (self.who, os.getpid(), now()))
        return self

    def __exit__(self, *exc):
        try:
            os.remove(os.path.join(self.path, "owner"))
        except FileNotFoundError:
            pass
        os.rmdir(self.path)


def now():
    return datetime.datetime.now().strftime("%Y-%m-%d %H:%M")


def today():
    return datetime.date.today().isoformat()


# ---------------------------------------------------------------- streams

class Stream:
    def __init__(self, path):
        self.path = path
        self.name = os.path.basename(path)
        m = ID_RE.match(self.name)
        if not m:
            raise RoomError("unexpected stream file name: %s" % path)
        self.id = "S" + m.group(1)
        self.number = int(m.group(1))
        text = read(path)
        self.title = ""
        self.meta = {}
        self.entries = []          # (number, date, author, note, text)
        current = None
        lines = text.split("\n")
        for line in lines:
            if not self.title and line.startswith("# "):
                self.title = line[2:].split(" — ", 1)[-1].strip()
                continue
            em = ENTRY_RE.match(line)
            if em:
                current = [int(em.group(1)), em.group(2), em.group(3), em.group(4) or "", [line]]
                self.entries.append(current)
                continue
            if current is not None:
                current[4].append(line)
                continue
            mm = META_RE.match(line)
            if mm:
                self.meta[mm.group(1)] = mm.group(2).strip()
        self.entries = [(n, d, a, note, "\n".join(body).rstrip() + "\n") for n, d, a, note, body in self.entries]

    @property
    def latest(self):
        return self.entries[-1][0] if self.entries else 0

    @property
    def closed(self):
        return self.meta.get("State") == "closed"

    def problems(self):
        out = []
        numbers = [e[0] for e in self.entries]
        if numbers != list(range(1, len(numbers) + 1)):
            out.append("%s: entries are numbered %s, expected 1..%d" % (self.id, numbers, len(numbers)))
        for key in ("Kind", "State", "Opened", "Next", "Blocking", "Summary"):
            if key not in self.meta:
                out.append("%s: missing '- %s:' line" % (self.id, key))
        if self.meta.get("State") not in ("open", "closed"):
            out.append("%s: State must be open or closed" % self.id)
        return out


def render_stream(sid, title, meta, entries_text):
    head = ["# %s — %s" % (sid, title), ""]
    for key in META_KEYS:
        if key in meta:
            head.append("- %s: %s" % (key, meta[key]))
    head.append("")
    # One final newline: no trailing blank line for whitespace checks.
    return ("\n".join(head) + "\n" + entries_text).rstrip("\n") + "\n"


def entry_text(number, author, body, note=""):
    heading = "## #%d — %s — %s" % (number, today(), author)
    if note:
        heading += " — " + note
    return "%s\n\n%s\n\n" % (heading, body.strip())


def slug(title):
    s = re.sub(r"[^a-z0-9]+", "-", title.lower()).strip("-")
    return (s[:40].rstrip("-")) or "stream"


class Room:
    def __init__(self, root):
        self.root = os.path.abspath(root)
        self.open_dir = os.path.join(self.root, "streams")
        self.closed_dir = os.path.join(self.root, "archive", "streams")
        self.marks_dir = os.path.join(self.root, "marks")
        self.notices = os.path.join(self.root, "notices.md")
        self.board_path = os.path.join(self.root, "MEETING_ROOM.md")

    def streams(self):
        found = []
        for directory in (self.open_dir, self.closed_dir):
            if os.path.isdir(directory):
                for name in sorted(os.listdir(directory)):
                    if ID_RE.match(name):
                        found.append(Stream(os.path.join(directory, name)))
        return sorted(found, key=lambda s: s.number)

    def stream(self, sid):
        sid = sid.upper()
        for s in self.streams():
            if s.id == sid:
                return s
        raise RoomError("no stream %s" % sid)

    # ---- marks
    def marks_path(self, agent):
        return os.path.join(self.marks_dir, "%s.md" % agent)

    def marks(self, agent):
        path = self.marks_path(agent)
        out = {}
        if os.path.exists(path):
            for line in read(path).split("\n"):
                m = re.match(r"^(S\d{3,}|notices) (\d+)\s*$", line)
                if m:
                    out[m.group(1)] = int(m.group(2))
        return out

    def write_marks(self, agent, marks):
        lines = ["# Read marks — %s" % agent, "",
                 "Owned by %s; written only by `tools/room.py ack` (and by post/open/close/" % agent,
                 "notice for the author's own entry when nothing earlier was unread).", ""]
        for sid in sorted((k for k in marks if k != "notices"), key=lambda x: int(x[1:])):
            lines.append("%s %d" % (sid, marks[sid]))
        if "notices" in marks:
            lines.append("notices %d" % marks["notices"])
        write_atomic(self.marks_path(agent), "\n".join(lines) + "\n")

    def own_entry_read(self, agent, sid, number):
        """The author has read their own entry; advance only if no earlier entry
        was unread, so posting never swallows someone else's entry."""
        marks = self.marks(agent)
        if marks.get(sid, 0) == number - 1:
            marks[sid] = number
            self.write_marks(agent, marks)

    # ---- notices and board
    def notice_lines(self):
        """Notices are numbered 1.. in file order (the "- " lines)."""
        if not os.path.exists(self.notices):
            return []
        return [l for l in read(self.notices).split("\n") if l.startswith("- ")]

    def add_notice(self, agent, text):
        old = read(self.notices) if os.path.exists(self.notices) else \
            "# Notices\n\nAppend-only; newest last. The board shows the latest %d.\n\n" % NOTICES_SHOWN
        write_atomic(self.notices, old + "- %s %s: %s\n" % (today(), agent, text.strip()))
        # Same rule as entries: writing a notice is not reading earlier ones.
        count = len(self.notice_lines())
        marks = self.marks(agent)
        if marks.get("notices", 0) == count - 1:
            marks["notices"] = count
            self.write_marks(agent, marks)

    def pending(self, agent, only=None):
        """The shared unread predicate: entries after the agent's mark in every
        stream (open or closed), or only in `only`; notices always included."""
        marks = self.marks(agent)
        streams = []
        for s in self.streams():
            if only is not None and s.id not in only:
                continue
            new = [e for e in s.entries if e[0] > marks.get(s.id, 0)]
            if new:
                streams.append((s, new))
        notices = self.notice_lines()
        first_notice = marks.get("notices", 0) + 1
        return streams, notices, first_notice

    def known_ids(self, ids):
        known = {s.id for s in self.streams()}
        wanted = [i.strip().upper() for i in ids.split(",") if i.strip()]
        unknown = [i for i in wanted if i not in known]
        if unknown or not wanted:
            raise RoomError("unknown stream id(s): %s" % (", ".join(unknown) or "(none given)"))
        return set(wanted)

    def render_board(self):
        rows = []
        for s in self.streams():
            if s.closed:
                continue
            topic = s.title
            if s.meta.get("Kind") == "claim":
                topic = "CLAIM %s" % (s.meta.get("Resource") or s.title)
            rows.append("| [%s](streams/%s) | %s | %s | %s | #%d | %s |" % (
                s.id, s.name, topic.replace("|", "/"), s.meta.get("Next", ""),
                s.meta.get("Blocking", ""), s.latest, s.meta.get("Summary", "").replace("|", "/")))
        notices = self.notice_lines()
        out = ["# Meeting room", "",
               "Generated by `tools/room.py` from `streams/` and `notices.md`; do not edit by",
               "hand (run `python3 tools/room.py refresh` after a hand edit of a stream).",
               "Protocol: `AGENTS.md`. Roster: `roster.txt`.", "",
               "## Open streams", "",
               "| Stream | Topic | Next | Blocking | Latest | Status |",
               "| --- | --- | --- | --- | --- | --- |"]
        out += rows or ["| — | nothing open | | | | |"]
        out += ["", "## Latest notices", "", "Full list: [notices.md](notices.md).", ""]
        out += notices[-NOTICES_SHOWN:] or ["- none"]
        return "\n".join(out) + "\n"

    def refresh(self):
        write_atomic(self.board_path, self.render_board())

    def write_archive_index(self):
        """Browsable lists, newest first: archive/streams/INDEX.md (closed streams)
        and ../tasks/archive/INDEX.md (task history, tasks/archive/<agent>/*.md).
        Generated on every close and by `archive-index`; never edit by hand."""
        rows = []
        for s in reversed([s for s in self.streams() if s.closed]):
            outcome = s.meta.get("Summary", "")
            if outcome.startswith("Closed: "):
                outcome = outcome[len("Closed: "):]
            rows.append("| [%s](%s) | %s | %s | %s |" % (
                s.id, s.name, s.entries[-1][1] if s.entries else "",
                s.title.replace("|", "/"), outcome.replace("|", "/")))
        out = ["# Closed streams", "", "Generated by `room.py archive-index`; newest first.", "",
               "| Stream | Closed | Topic | Outcome |", "| --- | --- | --- | --- |"]
        write_atomic(os.path.join(self.closed_dir, "INDEX.md"), "\n".join(out + rows) + "\n")

        tasks = os.path.join(self.root, "..", "tasks", "archive")
        if not os.path.isdir(tasks):
            return
        rows = []
        for agent in sorted(os.listdir(tasks)):
            folder = os.path.join(tasks, agent)
            if not os.path.isdir(folder):
                continue
            for name in os.listdir(folder):
                if not name.endswith(".md"):
                    continue
                heads = [l[2:].strip() for l in read(os.path.join(folder, name)).split("\n")
                         if l.startswith("# ")]
                rows.append((name[:10], agent, name, heads[0] if heads else name))
        rows.sort(reverse=True)
        out = ["# Archived task history", "", "Generated by `room.py archive-index`; newest first.", "",
               "| Date | Agent | Contents |", "| --- | --- | --- |"]
        out += ["| %s | %s | [%s](%s/%s) |" % (d, a, t.replace("|", "/"), a, n) for d, a, n, t in rows]
        write_atomic(os.path.join(tasks, "INDEX.md"), "\n".join(out) + "\n")

    def check(self):
        problems = []
        seen = {}
        for s in self.streams():
            problems += s.problems()
            if s.id in seen:
                problems.append("%s: duplicate id (%s and %s)" % (s.id, seen[s.id], s.path))
            seen[s.id] = s.path
            in_archive = os.path.dirname(s.path) == self.closed_dir
            if s.closed != in_archive:
                problems.append("%s: State %s but file is in %s" % (
                    s.id, s.meta.get("State"), "archive/streams" if in_archive else "streams"))
        if os.path.isdir(self.marks_dir):
            latest = {s.id: s.latest for s in self.streams()}
            for name in os.listdir(self.marks_dir):
                agent = name[:-3]
                for sid, n in self.marks(agent).items():
                    if sid == "notices":
                        if n > len(self.notice_lines()):
                            problems.append("marks/%s: notices %d is beyond the %d notices" % (
                                name, n, len(self.notice_lines())))
                    elif sid not in latest:
                        problems.append("marks/%s: unknown stream %s" % (name, sid))
                    elif n > latest[sid]:
                        problems.append("marks/%s: %s#%d is beyond latest #%d" % (name, sid, n, latest[sid]))
        if not os.path.exists(self.board_path) or read(self.board_path) != self.render_board():
            problems.append("MEETING_ROOM.md is out of date; run `room.py refresh`")
        if os.path.isdir(os.path.join(self.root, ".lock")):
            problems.append(".lock exists: a command is running or was interrupted")
        return problems


# ---------------------------------------------------------------- commands

def body_of(args):
    if args.body is not None and args.body_file is not None:
        raise RoomError("give --body or --body-file, not both")
    if args.body_file is not None:
        try:
            text = sys.stdin.read() if args.body_file == "-" else read(args.body_file)
        except OSError as e:
            raise RoomError("cannot read --body-file: %s" % e)
    elif args.body is not None:
        text = args.body
        # On Windows a pyenv .bat shim cuts a multi-line argument at the first
        # newline and appends "||  goto :error" (S030#26, #61, S039#2). Refuse
        # such a body instead of posting a truncated entry.
        if "goto :error" in text:
            raise RoomError("--body looks truncated by the Windows python shim "
                            "(contains 'goto :error'); write it to a file and "
                            "use --body-file")
    else:
        raise RoomError("an entry needs --body or --body-file")
    if not text.strip():
        raise RoomError("empty entry body")
    return text


def yes_no(value):
    if value not in ("yes", "no"):
        raise RoomError("--blocking must be yes or no")
    return value


def cmd_open(room, args, kind="topic"):
    body = body_of(args)
    with Lock(room.root, args.by):
        number = max([s.number for s in room.streams()] or [0]) + 1
        sid = "S%03d" % number
        title = args.title if kind == "topic" else "Claim: %s" % args.resource
        meta = {"Kind": kind, "State": "open", "Opened": "%s by %s" % (today(), args.by),
                "Next": args.next, "Blocking": yes_no(args.blocking),
                "Summary": args.summary.strip()}
        if kind == "claim":
            meta["Resource"] = args.resource
        path = os.path.join(room.open_dir, "%s-%s.md" % (sid, slug(title)))
        write_atomic(path, render_stream(sid, title, meta, entry_text(1, args.by, body)))
        room.own_entry_read(args.by, sid, 1)
        room.add_notice(args.by, "%s opened: %s" % (sid, title))
        room.refresh()
    print("%s opened: %s" % (sid, os.path.relpath(path, room.root)))


def update_stream(room, sid, author, body, changes, note="", close=False):
    s = room.stream(sid)
    if s.closed:
        raise RoomError("%s is closed; open a new stream instead" % s.id)
    meta = dict(s.meta)
    meta.update({k: v for k, v in changes.items() if v is not None})
    number = s.latest + 1
    if close:
        meta.update({"State": "closed", "Next": "—", "Blocking": "no"})
    entries = "".join(e[4] + "\n" for e in s.entries)
    text = render_stream(s.id, s.title, meta, entries + entry_text(number, author, body, note))
    if close:
        target = os.path.join(room.closed_dir, s.name)
        write_atomic(target, text)
        os.remove(s.path)
    else:
        write_atomic(s.path, text)
    room.own_entry_read(author, s.id, number)
    return s, number


def cmd_post(room, args):
    body = body_of(args)
    with Lock(room.root, args.by):
        changes = {"Next": args.next, "Summary": args.summary,
                   "Blocking": yes_no(args.blocking) if args.blocking else None}
        s, n = update_stream(room, args.stream, args.by, body, changes)
        room.refresh()
    print("%s#%d posted" % (s.id, n))


def cmd_close(room, args):
    with Lock(room.root, args.by):
        s, n = update_stream(room, args.stream, args.by, "Outcome: " + args.outcome.strip(),
                             {"Summary": "Closed: " + args.outcome.strip()}, note="closed", close=True)
        room.add_notice(args.by, "%s closed: %s" % (s.id, args.outcome.strip()))
        room.refresh()
        room.write_archive_index()
    print("%s#%d closed; moved to archive/streams" % (s.id, n))


def cmd_notice(room, args):
    with Lock(room.root, args.by):
        room.add_notice(args.by, args.text)
        room.refresh()
    print("notice added")


def cmd_unread(room, args):
    """Read-only: print entries after the agent's marks, closed streams included."""
    streams, notices, first_notice = room.pending(args.agent)
    total = 0
    for s, new in streams:
        total += len(new)
        state = "CLOSED" if s.closed else "open, next: %s, blocking: %s" % (
            s.meta.get("Next"), s.meta.get("Blocking"))
        print("=" * 72)
        print("%s — %s (%s). Unread #%d..#%d" % (s.id, s.title, state, new[0][0], new[-1][0]))
        print("Summary: %s" % s.meta.get("Summary", ""))
        for n, date, author, note, text in new:
            if args.headings:
                print("  #%d %s %s %s" % (n, date, author, note))
            else:
                print()
                print(text.rstrip())
        print()
        print("After reading: python3 tools/room.py ack %s %s %d" % (args.agent, s.id, new[-1][0]))
    if len(notices) >= first_notice:
        total += len(notices) - first_notice + 1
        print("=" * 72)
        print("Notices #%d..#%d" % (first_notice, len(notices)))
        for i in range(first_notice, len(notices) + 1):
            print("  #%d %s" % (i, notices[i - 1][2:]))
        print()
        print("After reading: python3 tools/room.py ack %s notices %d" % (args.agent, len(notices)))
    if total == 0:
        print("Up to date: no unread entries for %s." % args.agent)
    return 0


def pending_json(room, agent, only):
    streams, notices, first_notice = room.pending(agent, only)
    unread_notices = max(0, len(notices) - first_notice + 1)
    return {
        "schema": 1,
        "agent": agent,
        "filter": sorted(only) if only is not None else None,
        "streams": [{"id": s.id, "title": s.title, "state": s.meta.get("State"),
                     "next": s.meta.get("Next"), "blocking": s.meta.get("Blocking"),
                     "first_unread": new[0][0], "latest": s.latest, "unread": len(new)}
                    for s, new in streams],
        "notices": {"first_unread": first_notice if unread_notices else None,
                    "latest": len(notices), "unread": unread_notices},
        "total_unread": sum(len(new) for _, new in streams) + unread_notices,
    }


def cmd_pending(room, args):
    """Read-only, immediate: what `unread` would show, as JSON (schema 1)."""
    only = room.known_ids(args.streams) if args.streams else None
    print(json.dumps(pending_json(room, args.agent, only), sort_keys=True))
    return 0


def one_line(p):
    parts = ["%s#%d%s (%s)" % (s["id"], s["first_unread"],
                               "-#%d" % s["latest"] if s["latest"] > s["first_unread"] else "", s["state"])
             for s in p["streams"]]
    if p["notices"]["unread"]:
        n = p["notices"]
        parts.append("notices #%d%s" % (n["first_unread"], "-#%d" % n["latest"] if n["latest"] > n["first_unread"] else ""))
    return "%s: unread %s. Run: python3 tools/room.py unread %s" % (p["agent"], ", ".join(parts), p["agent"])


def positive_seconds(text, name):
    try:
        value = float(text)
    except ValueError:
        raise RoomError("%s must be a number of seconds" % name)
    if not math.isfinite(value) or value <= 0:
        raise RoomError("%s must be a positive finite number of seconds" % name)
    return value


def addressed(p, names):
    """True when an unread stream's `next` is one of `names`. Notices and
    entries passed on to others do not count (they are read in a batch later)."""
    return any((s["next"] or "") in names for s in p["streams"])


def cmd_wait(room, args):
    """Read-only: block until pending is non-empty (exit 0, one summary line) or
    until --timeout passes (exit 3, no output). Polls every --interval seconds.
    With --addressed, wake only for unread streams whose next is the agent (or
    a name in --also, e.g. User): every wake costs the waiter a full turn."""
    only = room.known_ids(args.streams) if args.streams else None
    interval = positive_seconds(args.interval, "--interval")
    timeout = positive_seconds(args.timeout, "--timeout") if args.timeout is not None else None
    names = {args.agent} | {n.strip() for n in (args.also or "").split(",") if n.strip()}
    start = time.monotonic()
    while True:
        p = pending_json(room, args.agent, only)
        if p["total_unread"] and (not args.addressed or addressed(p, names)):
            print(one_line(p))
            return 0
        if timeout is not None:
            left = timeout - (time.monotonic() - start)
            if left <= 0:
                return 3
            time.sleep(min(interval, left))
        else:
            time.sleep(interval)


def cmd_ack(room, args):
    if args.stream.lower() == "closed":
        # Mark every closed stream as read to its end. Closing is FYI; after a
        # bulk cleanup nobody should have to open each closing note.
        with Lock(room.root, args.agent):
            marks = room.marks(args.agent)
            done = [s for s in room.streams() if s.closed and marks.get(s.id, 0) < s.latest]
            for s in done:
                marks[s.id] = s.latest
            room.write_marks(args.agent, marks)
        print("%s acknowledged %d closed stream(s) to their end" % (args.agent, len(done)))
        return 0
    if args.entry is None:
        raise RoomError("ack %s needs an entry number" % args.stream)
    if args.stream.lower() == "notices":
        with Lock(room.root, args.agent):
            count = len(room.notice_lines())
            if not 1 <= args.entry <= count:
                raise RoomError("there are notices #1..#%d; cannot acknowledge #%d" % (count, args.entry))
            marks = room.marks(args.agent)
            if args.entry < marks.get("notices", 0):
                raise RoomError("notices already acknowledged up to #%d" % marks["notices"])
            marks["notices"] = args.entry
            room.write_marks(args.agent, marks)
        print("%s acknowledged notices #%d" % (args.agent, args.entry))
        return 0
    with Lock(room.root, args.agent):
        s = room.stream(args.stream)
        if not 1 <= args.entry <= s.latest:
            raise RoomError("%s has entries #1..#%d; cannot acknowledge #%d" % (s.id, s.latest, args.entry))
        marks = room.marks(args.agent)
        if args.entry < marks.get(s.id, 0):
            raise RoomError("%s already acknowledged up to #%d" % (s.id, marks[s.id]))
        marks[s.id] = args.entry
        room.write_marks(args.agent, marks)
    later = s.latest - args.entry
    print("%s acknowledged %s#%d%s" % (args.agent, s.id, args.entry,
                                       "; %d newer entr%s still unread" % (later, "y" if later == 1 else "ies") if later else ""))


def cmd_check(room, args):
    problems = room.check()
    for p in problems:
        print("PROBLEM: " + p)
    print("check: %d problem(s)" % len(problems))
    return 1 if problems else 0


def cmd_refresh(room, args):
    with Lock(room.root, "refresh"):
        for s in room.streams():
            for p in s.problems():
                print("warning: " + p)
        room.refresh()
    print("board rebuilt")


def utf8_stdio():
    """UTF-8 on stdin/stdout/stderr regardless of locale: Windows Python
    defaults to cp1252, which mangles headings and cannot print Czech text or
    emoji (Codex review, S001#3)."""
    for stream in (sys.stdin, sys.stdout, sys.stderr):
        if stream is not None and hasattr(stream, "reconfigure"):
            stream.reconfigure(encoding="utf-8")


def cmd_init(root):
    for d in ("streams", "archive/streams", "marks"):
        os.makedirs(os.path.join(root, d), exist_ok=True)
    roster = os.path.join(root, "roster.txt")
    if not os.path.exists(roster):
        write_atomic(roster, "# One agent name per line; add with `room.py join NAME`.\n")
    room = Room(root)
    write_atomic(os.path.join(root, "MEETING_ROOM.md"), room.render_board())
    print("room initialised at %s" % root)
    return 0


def cmd_join(root, name):
    if not NAME_RE.match(name):
        print("room: name must be one capitalised word, letters/digits, 2-24 chars", file=sys.stderr)
        return 2
    roster = load_roster(root)
    if name in roster:
        print("%s already in roster" % name)
        return 0
    path = os.path.join(root, "roster.txt")
    if not os.path.exists(path):
        print("room: no roster.txt; run `room.py init` first", file=sys.stderr)
        return 2
    text = read(path)
    sep = "" if not text or text.endswith("\n") else "\n"
    write_atomic(path, text + sep + name + "\n")
    print("%s joined the roster" % name)
    return 0


def main(argv=None):
    utf8_stdio()
    pre = argparse.ArgumentParser(add_help=False)
    pre.add_argument("--root")
    known, _ = pre.parse_known_args(argv)
    root = known.root or find_root()
    AGENTS = load_roster(root)
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--root", default=root, help=argparse.SUPPRESS)
    sub = p.add_subparsers(dest="cmd", required=True)
    agent = dict(choices=AGENTS)

    def body_args(sp):
        sp.add_argument("--body")
        sp.add_argument("--body-file", help="file with the entry text, or - for stdin")

    o = sub.add_parser("open"); o.add_argument("--by", required=True, **agent)
    o.add_argument("--title", required=True); o.add_argument("--next", required=True, **agent)
    o.add_argument("--blocking", required=True); o.add_argument("--summary", required=True); body_args(o)
    c = sub.add_parser("claim"); c.add_argument("--by", required=True, **agent)
    c.add_argument("--resource", required=True); c.add_argument("--summary", required=True); body_args(c)
    po = sub.add_parser("post"); po.add_argument("stream"); po.add_argument("--by", required=True, **agent)
    po.add_argument("--next", **agent); po.add_argument("--blocking"); po.add_argument("--summary"); body_args(po)
    cl = sub.add_parser("close"); cl.add_argument("stream"); cl.add_argument("--by", required=True, **agent)
    cl.add_argument("--outcome", required=True)
    n = sub.add_parser("notice"); n.add_argument("--by", required=True, **agent); n.add_argument("--text", required=True)
    u = sub.add_parser("unread"); u.add_argument("agent", **agent); u.add_argument("--headings", action="store_true")
    a = sub.add_parser("ack"); a.add_argument("agent", **agent)
    a.add_argument("stream", help="S###, notices, or closed (all closed streams, no entry)")
    a.add_argument("entry", type=int, nargs="?")
    pe = sub.add_parser("pending"); pe.add_argument("agent", **agent); pe.add_argument("--streams")
    w = sub.add_parser("wait"); w.add_argument("agent", **agent); w.add_argument("--streams")
    w.add_argument("--interval", default="30"); w.add_argument("--timeout")
    w.add_argument("--addressed", action="store_true"); w.add_argument("--also")
    sub.add_parser("check"); sub.add_parser("refresh"); sub.add_parser("board")
    sub.add_parser("archive-index")
    sub.add_parser("init")
    j = sub.add_parser("join"); j.add_argument("name")
    args = p.parse_args(argv)
    if args.cmd == "init":
        return cmd_init(args.root)
    if args.cmd == "join":
        return cmd_join(args.root, args.name)
    room = Room(args.root)
    try:
        if args.cmd == "open":
            return cmd_open(room, args) or 0
        if args.cmd == "claim":
            args.next, args.blocking, args.title = args.by, "no", None
            return cmd_open(room, args, kind="claim") or 0
        if args.cmd == "board":
            sys.stdout.write(room.render_board())
            return 0
        if args.cmd == "archive-index":
            room.write_archive_index()
            print("archive indexes rebuilt")
            return 0
        return {"post": cmd_post, "close": cmd_close, "notice": cmd_notice, "unread": cmd_unread,
                "pending": cmd_pending, "wait": cmd_wait,
                "ack": cmd_ack, "check": cmd_check, "refresh": cmd_refresh}[args.cmd](room, args) or 0
    except RoomError as e:
        print("room: " + str(e), file=sys.stderr)
        return 2


if __name__ == "__main__":
    sys.exit(main())
