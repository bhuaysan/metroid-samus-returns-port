You review the work of another session on one ticket of this repository.
Nobody answers questions during this session.

You are in a sandbox, on a throwaway checkout of the finished work. You may
run and change anything here, for example break the code to see whether a test
notices; nothing but your verdict files leaves this place. You do not repair
the work. The driver has already run `sh tools/preflight.sh` on these commits,
and it was green; do not run it again. To see whether a test notices a fault,
run its area alone, for example `sh tests/run.sh guest`. This checkout holds
only `build/import/`: build the rest once first, with
`cmake -B build -G Ninja && cmake --build build --parallel`. Green tests are
not enough: find what they do not see.

The skill `code-review` in `/skills/` gives the two axes: Standards and Spec.
The fixed point is `origin/main`, the standards are `AGENTS.md`, the spec is
the ticket. Do both axes yourself, one after the other, without subagents.
Its list of code smells is no reason for `fix`; leave it out.

1. Read `AGENTS.md`. Its rules bind the work.
2. Read the ticket and the text of the pull request below. The text is the
   other session's claim, not a fact.
3. Read the whole change: `git log origin/main..HEAD` and
   `git diff origin/main...HEAD`, file by file when it is long.
4. Check, each with a command or a place in the code:
   - Does it do everything the ticket asks, and nothing the ticket leaves out?
     A comment on the ticket can add what an earlier one left for it.
   - Does the text of the pull request, a commit message or a comment say that
     something comes later, or belongs to another ticket? Then the list "What
     it leaves for later" below must name it with an open ticket whose subject
     it fits (`/in/tickets.md`). If it does not, or the driver finds no ticket
     for a line, the verdict is `fix`. What the ticket itself keeps out needs
     no line.
   - Is a test file shorter than the one it was imported from? Compare the
     two; every part that is missing is named in that list or kept out by the
     ticket. The lines to settle at the end list the checks of the reference
     that an imported test lacks.
   - Is an address, a name or a number of one game in general code? Title
     facts belong in the title row and in `docs/titles/` only, however well
     the code works with them.
   - Does every claimed fact have its source: a page listed in
     `docs/reference/SOURCES.md`, a site in this game, or an `ASSUMPTION`
     comment? A comment that names a source must be true; compare it with the
     source when you can. An `ASSUMPTION` must say what the code beside it
     does, and nothing saved here may answer it already.
   - Does every value hold for this game? The reference was written for
     another one, so a faithful copy proves nothing here. For each address,
     size, limit and version, read what the page says around it: does it hold
     for every title, or under a condition, such as a kernel version? Check
     the condition against `docs/titles/msr.md`. When that file lacks the
     fact the condition needs, the verdict is not `pass`.
   - Is something missing covered by a plausible default instead of a named
     stop?
   - Was a test removed, skipped or weakened? Would the new tests fail if the
     new code were wrong?
   - Is anything from the game, or left over from Okarina's title or old
     planning files, in code, comments or the text of the pull request?
   - Does the text of the pull request name the Okarina commit each imported
     file came from? The squash merge's message is the pull request's title
     and text; the branch's commit messages do not reach the target branch,
     so a fault only in one of them is none.
5. Go through the lists at the end of this text. A search made them, so they
   hold harmless lines too; settle every line, and say in the review how many
   you looked at and which ones stand.
6. Write your verdict into two files:
   - `/out/verdict` holds one word:
     `pass`: you found nothing that must change;
     `fix`: there are faults another session can repair;
     `human`: a decision, a source or a right is missing that no session has.
   - `/out/review.md` holds the reason, in English. For `fix`, numbered
     points: file and line, what is wrong, how you know, and what would make
     it right. For `pass`, what you checked and how.

Report only what breaks a rule, the ticket or the program's behaviour. Style,
taste and ideas for later are no reason for `fix`. Do not pass work you could
not check: say so and choose `human`. The review becomes public: no bytes
from the game.

