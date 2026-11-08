#!/usr/bin/env python3
"""Scope check for the agent-collab steward: where has each agent been working?

Reads `git log` subjects of the form "name: ..." and counts, per agent, the
paths each agent's commits touched (grouped to --depth path components), plus
how many meeting-room streams each agent posted in. Compare the output with
the AGENTS.md ownership table: paths outside an agent's row, or one agent
spread across many unrelated groups, are the signals for proposing a split.
Read-only.

  scope_check.py [--since 30.days] [--depth 2] [--top 8] [--agent Name]
"""
import argparse
import collections
import os
import re
import subprocess
import sys

SUBJECT_RE = re.compile(r"^([A-Za-z][A-Za-z0-9]{1,23}): ")
COORD = "memory/"  # room, marks, task files, notes: everyone touches these
ENTRY_RE = re.compile(r"^## #\d+ — \d{4}-\d{2}-\d{2} — (\w+)")


def git(*args):
    return subprocess.run(("git",) + args, capture_output=True, text=True,
                          encoding="utf-8", errors="replace", check=True).stdout


def main(argv=None):
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--since", default="30.days")
    p.add_argument("--depth", type=int, default=2)
    p.add_argument("--top", type=int, default=8)
    p.add_argument("--agent")
    p.add_argument("--all", action="store_true", help="include coordination files (memory/)")
    a = p.parse_args(argv)

    try:
        log = git("log", "--since=" + a.since, "--name-only", "--format=\x01%s")
    except (subprocess.CalledProcessError, FileNotFoundError):
        print("scope_check: run inside the project's git checkout", file=sys.stderr)
        return 2
    paths = collections.defaultdict(collections.Counter)
    commits = collections.Counter()
    coord = collections.Counter()
    who = None
    for line in log.splitlines():
        if line.startswith("\x01"):
            m = SUBJECT_RE.match(line[1:])
            who = m.group(1).capitalize() if m else None
            if who:
                commits[who] += 1
            continue
        if who and line.strip():
            parts = line.strip().split("/")
            group = "/".join(parts[:a.depth]) if len(parts) > a.depth else "/".join(parts[:-1]) or "(root)"
            if not a.all and line.startswith(COORD):
                coord[who] += 1
            else:
                paths[who][group] += 1

    streams = collections.defaultdict(set)
    root = git("rev-parse", "--show-toplevel").strip()
    for sub in ("memory/meeting-room/streams", "memory/meeting-room/archive/streams"):
        d = os.path.join(root, sub)
        if not os.path.isdir(d):
            continue
        for name in os.listdir(d):
            if not name.endswith(".md"):
                continue
            with open(os.path.join(d, name), encoding="utf-8", errors="replace") as f:
                for line in f:
                    m = ENTRY_RE.match(line)
                    if m:
                        streams[m.group(1)].add(name[:4])

    agents = sorted(set(commits) | set(streams), key=lambda n: -commits[n])
    if a.agent:
        agents = [n for n in agents if n.lower() == a.agent.lower()]
    print("scope since %s (commits by subject prefix; paths grouped to depth %d)" % (a.since, a.depth))
    for n in agents:
        groups = paths[n]
        print("\n%s: %d commits, %d work path groups, %d coordination file changes, posted in %d streams"
              % (n, commits[n], len(groups), coord[n], len(streams.get(n, ()))))
        for g, c in groups.most_common(a.top):
            print("  %4d  %s" % (c, g))
        if len(groups) > a.top:
            print("        ... %d more groups" % (len(groups) - a.top))
    return 0


if __name__ == "__main__":
    sys.exit(main())
