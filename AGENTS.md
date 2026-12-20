# metroid-samus-returns-port

A native port of *Metroid: Samus Returns* (3DS, EUR) to the Anbernic RG DS
(Android) and the RG DS Plus (BananaOS). The device runs the game's own
32-bit ARM code. We write the kernel, the services and a PICA200 to GLES
renderer. This repository holds no game data.

Talk to the maintainer in German. Code, comments, commit messages and docs
are English.

## Rules that do not bend

1. **Clean room.** Never read emulator source, recompilers, decompilations or
   leaked documents. Allowed: saved public pages in `docs/reference/`, file
   format descriptions the maintainer approved, our own game image in
   Ghidra, and Azahar as an unchanged black box (pictures, sound, guest state
   through its GDB stub; not its source, its log or its debug windows).
   A source that is not clearly allowed is not allowed until the maintainer
   says so.
2. **No game data in git.** The dumps are in `romfiles/`. They, anything
   extracted from them and all of `build/` stay out. No bytes from the game
   in code, docs, tickets or commits; only offsets, types, addresses and
   counts.
   This repository is public, and so is every ticket, pull request and
   comment. What is written there cannot be taken back.
3. **Stop by name, never guess.** What the port does not implement ends the
   run with a line that names it. Do not cover a stop with a plausible
   default.
4. **One ticket, one branch, one pull request.** Never commit on `main`.

## Azahar and Ghidra in a session with the maintainer

Both are allowed by rule 1, and a session may start and stop them itself. The
loop's sandbox has neither; a loop ticket that needs them is `needs-human`.

- Azahar, unchanged, from the repository root:
  `flatpak run --user --socket=x11 --env=QT_QPA_PLATFORM=xcb --filesystem="$PWD/romfiles:ro" org.azahar_emu.Azahar -g 24689 "$PWD/romfiles/<dump>.cci"`.
  Stop only an instance you started: `flatpak kill org.azahar_emu.Azahar`.
  It is set to Old 3DS mode, as the port answers (APT GetTargetPlatform in
  `runtime/hle/ipc_apt.cpp`).
- Its GDB stub (port 24689) is the only way in: guest registers and memory at
  breakpoints, through `gdb -batch -nx -x <script>` with a Python script.
  Not its source, its log or its debug windows.
  - Only ARM breakpoints fire; Thumb ones never do.
  - gdb's `stop()` must not add breakpoints; set them all before `continue`.
  - Every stop costs time, so do not break on VBlank paths; read a counter
    the game keeps instead.
  - A breakpoint changes the game's timing: compare orders of events, not
    VBlank counts.
- Our own guest takes the same scripts: `QEMU_GDB=<port>` in the environment
  of `tools/run-guest.sh` makes qemu wait for gdb on that port.
- Ghidra runs through the REA MCP server on `build/import/code.elf`.
- What Azahar or Ghidra show is game data: traces stay under
  `build/oracle/`, and code, docs, tickets and commits name only addresses,
  offsets, ids and counts, never decompiled code or game values.

## The unattended loop

- One ticket per session. The ticket is the request to commit.
- A milestone's tickets are merged into its branch, `milestone/<number>-<name>`. It reaches `main` by one pull request, which the maintainer merges.
- Web access only through `tools/fetch-reference.sh`, and only to the hosts in `docs/reference/ALLOWED-HOSTS`. No search engines. A fetched page is saved and cited; a fact without a saved page is not used.
- A host that is not on the list stops the ticket: label it `needs-human` and name the page you need.
- No questions during a run. Label the ticket `needs-human`, write what you
  need, and end the session.
- After three failed attempts: label the ticket `blocked`, write what you
  tried and what you measured, and end the session.
- Never replace a reference frame or a golden. Never delete or skip a test.
- A change to this file, `docs/reference/ALLOWED-HOSTS` or `tools/loop/` needs the maintainer.
- A played run needs the maintainer at the device. Use replays.
- Never stop BananaOS's menu or a process the loop did not start.
- No subagents. Do the work in this session.
- A loop session runs in a sandbox without GitHub access. "Label the ticket" and "write what you need" then mean the outcome files its prompt names; the driver sets the label and posts the text.
- End your last message with one line:
  `LOOP: pr|blocked|needs-human <one sentence>`.

## Importing from Okarina-RGDS

The runtime comes from <https://github.com/bhuaysan/Okarina-RGDS>
(GPL-3.0-or-later), one module at a time. This repository starts empty and
has its own history.

- A file comes over only through a ticket, together with its tests.
- Remove Ocarina addresses, title patches and references to old planning
  files before the commit.
- A fact proven only by an Ocarina call site needs a saved page, a site in
  this game, or `// ASSUMPTION: <fact>; flips if <what>`.
- Name the Okarina commit the file came from in the commit message.
- Not imported: Ocarina's title rows and patches, its builder, its website,
  the recompiler's leftovers and the old overnight loop.

## How we work

- A finding on the device decides the next step. Reproduce it with a replay,
  change one thing, replay again, and report both numbers.
- A comment that states a number says where it was measured.
- Host first, then the device. A result counts only on the device.
- Small commits that say what changed and why.
