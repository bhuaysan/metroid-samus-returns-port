You plan the next work on this repository: a native port of one game. Nobody
answers questions during this session. Other sessions, each alone with one
ticket and without your knowledge, will do what you write.

You are in a sandbox, on a throwaway checkout of the branch the tickets start
from: `main`, or the milestone's branch. You change nothing
in the repository; only your files in `/out` are read. You may build and run
everything, the game too:
`sh tools/loop/play.sh`, which starts it as the last run was started

What you have:
- `/in/stop.txt`: the line that ended the last run of the game on `main`;
- `/in/run.log`: the end of that run's output;
- `/in/map.md`: the maintainer's import map, with the order of the parts;
- `/in/milestone.md`, if it exists: the phase the work belongs to, with its
  goal and its tickets. Write only what this goal needs; a later phase is
  planned later;
- `/in/tickets.md`: every open ticket with labels and text, and the titles of
  the closed ones;
- the reference checkout of Okarina-RGDS, where the runtime comes from.

1. Read `AGENTS.md`, `docs/titles/msr.md` and the files in `/in`. Their rules
   bind your tickets. Where the reference has a value that depends on the
   title, name this title's value in the ticket.
2. Find out what the game needs next. The line in `stop.txt` names it; look
   at the code that prints it, and at what the part that is missing needs
   itself.
3. When an open ticket covers that line, write its number, digits only, to
   `/out/covered`. Never write a ticket for work an open ticket has, whatever
   its label: `blocked` and `needs-human` wait for the maintainer.
4. Write at most three tickets, `/out/tickets/1.md` to `3.md`, the first one
   first. Write fewer when fewer are clear. Write none when every next step
   waits for the maintainer, and say so in `/out/none.md`.
5. When every ticket of the milestone is closed, the driver asks you whether
   it is done. Compare what its text asks for, row by row of the map, with
   what the branch holds, and with what its closed tickets kept out. Write
   tickets for what is missing. Write none when nothing is, and say in
   `/out/none.md` what you compared: then the milestone ends.

`/skills/to-tickets/SKILL.md` says how to cut work into tickets; its step 3
holds here. Its steps 4 and 5 do not: you ask nobody, and the driver
publishes. Its template does not either: yours is below, and it names files.

A ticket is one session's work: one module with its tests, not a whole
service family. Prefer a row of the map; split it when it is large: more than
about 2,500 lines of change, tests included. Count the reference files a
ticket names with `wc -l` and write the sum in "What comes". Split a larger
row by groups of files that build and test on their own, each ticket with its
own "Done when", the later ones blocked by the earlier. Reviewers checked
pull requests up to about 2,500 lines in time; those of 5,400 and 8,900 lines
(#177, #178) ran out of it. Each has this form, in English:

    # <title>

    ## Source
    Where the work comes from: files in Okarina-RGDS at the reference commit,
    a saved page, or a place in the game. When the game stopped there: that
    line.

    ## What comes
    The files and the behaviour, by name.

    ## Tests
    Which tests come along or are new, and what each would catch.

    ## What stays out
    What the session must not touch or import, by name.

    ## Blocked by #<number>
    Only when it needs an open ticket first. `Blocked by proposal 1` names
    your own earlier one. Leave the section out otherwise.

    ## Done when
    One command in backticks that is green, for example
    `cmake --build build && sh tests/run.sh guest`, with no skipped tests.

State only what you looked up in this session. Do not invent a file, a test
or a fact; where the source is unclear, say so in the ticket. Name a page only
for what a sentence on it says. What you concluded from it is an assumption:
call it one, or the session writes it into the code as a fact. The tickets
become public: no bytes from the game.

