You are working alone on one ticket of this repository. Nobody answers
questions during this session.

You are in a sandbox. There is no GitHub access and no other project here.
The network reaches the hosts in `docs/reference/ALLOWED-HOSTS` only; use
`tools/fetch-reference.sh`. The game image is in `build/import/`, read-only.
After the session a driver tests your commits on a fresh clone, pushes them
and opens the pull request. Do not push, and do not change git hooks.

Skills lie in `/skills/`. They are written for a session with a person at hand.
Where one wants to ask somebody, start a subagent, use GitHub or go against
`AGENTS.md`, this text wins: decide from the ticket and do the work yourself.

1. Read `AGENTS.md`. Its rules bind you. Where it says to label a ticket or
   to write on it, write the outcome files below instead.
2. Read the ticket below. Read only the files and the one chapter it names,
   and `docs/titles/msr.md`: what is known of this game. Imported code was
   written for another one. Where a page ties a value to a condition, such as
   a kernel version, check the condition against that file. The ticket's
   facts are claims too: what it says of a page must stand on that page.
3. Do the work on the current branch, in small commits. Only what is
   committed counts. Use the skill `tdd` for behaviour you write or change;
   the places to test at are agreed: the ticket's Tests section names them.
   Imported code brings its tests along, whole: only comments, and what names
   the other game, change. A check that does not come along is kept out by the
   ticket or gets a line in `/out/later.md` (step 6). When a check stays red
   after your first repair, use the skill `diagnosing-bugs` instead of a
   second guess.
4. A reviewer reads your commits next. Do its work first: answer step 4 of
   `tools/loop/review.md` for your own change, and settle every line that
   `sh tools/loop/review-hints.sh origin/main HEAD` prints, the checks an
   imported test lacks among them. Comments are the usual fault: a page that
   is not in `docs/reference/SOURCES.md`, a note that does not exist here,
   half of a reference that was cut, a page named for more than it says, an
   `ASSUMPTION` that the code beside it does not follow.
5. Then, with everything committed, run the checks the ticket names that
   preflight does not, and `sh tools/preflight.sh --since origin/main` once:
   it builds, runs the guard and runs every test area you touched, so a
   `sh tests/run.sh` of the same area just before it only doubles the time.
   Runs while you work are yours to choose. When you change something after
   it, run it again. The full stage is the driver's, after you. A result
   counts only when its command printed it in this session.
6. End in exactly one of three ways, with files in `/out`:
   - the work is done, checked and committed: `/out/outcome` holds `pr`,
     `/out/title` the title of the pull request, `/out/body.md` its text in
     three parts: Change, Evidence, Risk. Title and text become the message
     of the squash commit: name there the Okarina commit each imported file
     came from;
   - you tried three times and it does not work: `/out/outcome` holds
     `blocked`, `/out/body.md` what you tried and what you measured;
   - a decision or a fact is missing: `/out/outcome` holds `needs-human`,
     `/out/body.md` what you need.
   The files are in English and become public: no bytes from the game.

   What the ticket asks and your work does not bring gets a line in
   `/out/later.md`: `- #<number>: <what is missing, with file names>`. The
   number is the open ticket that has to bring it; `/in/tickets.md` lists
   them. The driver tells that ticket. A word about it in the text of the pull
   request alone reaches nobody: the parts of four tests were lost that way.
   When no open ticket fits, do it now, or end as `needs-human` and name it.
   What the ticket itself keeps out needs no line.
7. End your last message with one line:
   `LOOP: pr|blocked|needs-human <one sentence>`

The ticket follows.

