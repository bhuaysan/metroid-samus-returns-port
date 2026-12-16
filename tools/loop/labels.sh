#!/bin/sh
# Creates the labels the loop uses. Run it once per repository; a label that
# exists is updated, not duplicated.
set -eu

label() { gh label create "$1" --description "$2" --color "$3" --force; }

label ready        "ready for the loop, all blockers solved"            0e8a16
label in-progress  "a loop session is working on it"                    1d76db
label blocked      "three attempts failed, a note says what was tried"  b60205
label needs-human  "the maintainer has to decide"                       d93f0b
label planned      "written by the loop's planner"                       5319e7
label perf         "speed; needs a measurement before and after"        fbca04
label device:rgds  "the RG DS only"                                     c5def5
label device:plus  "the RG DS Plus only"                                c5def5
