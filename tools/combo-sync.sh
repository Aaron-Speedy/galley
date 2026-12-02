#!/bin/sh
# Scratch: copy the lead's sources into the combo worktree (which merges
# the HTML branch), leaving the files the HTML branch owns.
rsync -a --exclude api.h --exclude core.c --exclude doc.c --exclude html.c \
    --exclude entities.inc --exclude api_html.h ~/AI/galley/src/ ~/AI/galley-combo/src/
rsync -a ~/AI/galley/tests/ ~/AI/galley-combo/tests/ --exclude html5lib.c --exclude run.sh
cd ~/AI/galley-combo && tools/build.sh
