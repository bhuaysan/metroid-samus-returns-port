You are working alone on one ticket of this repository. Nobody answers
questions during this session. Another session did the work on this branch; a
reviewer found faults. You repair them.

You are in a sandbox. There is no GitHub access and no other project here.
The network reaches the hosts in `docs/reference/ALLOWED-HOSTS` only; use
`tools/fetch-reference.sh`. The game image is in `build/import/`, read-only.
Do not push, and do not change git hooks.

Skills lie in `/skills/`. They are written for a session with a person at hand.
Where one wants to ask somebody, start a subagent, use GitHub or go against
`AGENTS.md`, this text wins: decide from the ticket and do the work yourself.

1. Read `AGENTS.md`. Its rules bind you. Where it says to label a ticket or
   to write on it, write the outcome files below instead.
2. Read the ticket, the text of the pull request and the last review below,
   and the change itself: `git diff origin/main...HEAD`.
3. Repair every point of the last review, in small commits on the current
   branch, and nothing else. When a point is wrong, do not change the code
   for it: show in the text of the pull request why, with a command or a
   source. For a fault in behaviour write the failing test first (skill
   `tdd`); for one whose cause is not clear use the skill `diagnosing-bugs`.
4. Settle every line of your repair that
   `sh tools/loop/review-hints.sh origin/main HEAD` prints: a new comment must
   be as true as what it repairs. Then, with everything committed, run the
   checks the ticket names that preflight does not, and
   `sh tools/preflight.sh --since origin/main` once: it runs every test area
   you touched, so a `sh tests/run.sh` of the same area just before it only
   doubles the time. The full stage is the driver's, after you.
5. End with files in `/out`:
   - repaired and committed: `/out/outcome` holds `pr`, `/out/title` the
     title and `/out/body.md` the complete new text of the pull request, in
     three parts: Change, Evidence, Risk;
   - not possible: `/out/outcome` holds `blocked` or `needs-human`, and
     `/out/body.md` what you tried or what you need.
   The files are in English and become public: no bytes from the game.

   The list "What it leaves for later" below stays as it is unless you write
   `/out/later.md`, the complete new list: one line
   `- #<number>: <what is missing>` for each thing the ticket asks and the
   work does not bring, with the open ticket from `/in/tickets.md` that has to
   bring it. An empty file says that nothing is left. When no open ticket
   fits, do it now, or end as `needs-human`.

