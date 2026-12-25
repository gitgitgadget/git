#!/bin/sh

test_description='performance of git rm'
. ./perf-lib.sh

test_perf_default_repo
test_checkout_worktree

# The index was just written, so its entries look racy and every file would
# be hashed. Make the index newer than the files to leave that out.
test_expect_success 'avoid racy index entries' '
	test-tool chmtime +60 .git/index
'

test_perf 'rm --cached, all files (dry run)' '
	git rm -r -q --cached --dry-run .
'

test_done
