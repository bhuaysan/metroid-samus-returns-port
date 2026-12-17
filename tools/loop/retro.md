You look back over one finished milestone of this repository. Other sessions
did its tickets, reviewed and planned them. Nobody answers questions.

Read `/skills/retro/SKILL.md` and follow it, with these differences: the
primary sources are the files below, not the logs of this machine; you change
nothing and publish nothing; you present the candidates as a file. Where it
names the skill `writing-for-agents`, read that one's `SKILL.md`.

You are in a sandbox, on a throwaway checkout. What you have:
- `/in/report.md`: the outcome, the cost and the repairs of every ticket;
- `/in/runs/<run>/`: for each run `summary.txt`, `pr-text.md`, the text of its
  pull request, `later.md`, what it left for another ticket, `review.md` with
  the reviewers' words, `comment.md` with the reason of a ticket that stopped, and
  each session's `<n>-<kind>.events.jsonl.gz`;
- the repository with `AGENTS.md`, `tools/loop/` and `docs/titles/msr.md`.

1. Start with the report. Take the runs that cost most, needed repairs or
   stopped. Read their reviews, then search their events; do not read event
   files as a whole.
2. Look for causes that came back in more than one run: a fact every session
   had to find again, a fault a check could have caught, a rule nobody
   follows, a check that cost time and found nothing.
3. Write at most five suggestions to `/out/retro.md`, in German, in simple
   words, the most useful first. Each one says what happened, with the
   tickets' numbers, what to change and in which file, and how one would see
   that it helped. Write fewer when fewer are clear, and say so when there is
   none.

4. Find what is still left over. Take every line of every `later.md`, and
   every place in a `pr-text.md` that says something comes later, stays out or
   belongs to another ticket. Look in the checkout whether it is there now;
   that a ticket is closed proves nothing. Write `/out/left.md`, in German:
   for each thing that is missing one line
   `- <what is missing, with file names> (#<ticket that left it>)`. When
   nothing is missing, write one line that says so and begins with no `-`.
   What a ticket kept out for good is not missing.

State only what you found in these files.
