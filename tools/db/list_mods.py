#!/usr/bin/env python3
"""mods/patches.txt's second part: the .JMP patches and the mods (folders)
that ship in mods/, by their names. Mods & patches lists them apart from the
user's own, which on Windows share the folder (native/app/mod_fit.c). The
first part, the database's .ips patches, is build_db.py's and stays.

  list_mods.py <repo> [--check]

Run it after adding or taking away one; --check only says whether the list
is right (exit 1 if it isn't).
"""
import os
import sys

HEAD = ('# The others that come with xbased, by their names (tools/db/list_mods.py):\n'
        '# .JMP patches and mods\n')


def names(repo):
    mods, out = os.path.join(repo, 'mods'), []
    for d in sorted(os.listdir(mods)):
        p = os.path.join(mods, d)
        if not os.path.isdir(p):
            continue
        for f in sorted(os.listdir(p)):
            if f.lower().endswith('.jmp'):
                out.append('%s/%s' % (d, f))
            elif os.path.exists(os.path.join(p, f, 'mod.txt')):
                out.append('%s/%s/' % (d, f))
    return out


def text(repo):
    with open(os.path.join(repo, 'mods', 'patches.txt'), encoding='utf-8') as f:
        first = f.read().split(HEAD)[0]
    return first + HEAD + ''.join(n + '\n' for n in names(repo))


def write(repo):
    t = text(repo)
    with open(os.path.join(repo, 'mods', 'patches.txt'), 'w', encoding='utf-8', newline='\n') as f:
        f.write(t)


if __name__ == '__main__':
    repo = sys.argv[1]
    with open(os.path.join(repo, 'mods', 'patches.txt'), encoding='utf-8') as f:
        same = f.read() == text(repo)
    if '--check' in sys.argv:
        print('mods/patches.txt:', 'right' if same else 'run tools/db/list_mods.py')
        sys.exit(0 if same else 1)
    write(repo)
    print('mods/patches.txt:', len(names(repo)), 'names')
