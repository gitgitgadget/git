#!/bin/sh

test_description='Tests listing object info performance'
. ./perf-lib.sh

test_perf_large_repo

test_expect_success 'list the files in HEAD' '
	git ls-tree -r --format="%(objecttype) HEAD:%(path)" HEAD >entries &&
	sed -n "s/^blob //p" entries >head-paths
'

test_perf 'cat-file --batch-check' '
	git cat-file --batch-all-objects --batch-check
'

test_perf 'list all objects (sorted)' '
	git cat-file --batch-all-objects --batch-check="%(objectname)"
'

test_perf 'list all objects (unsorted)' '
	git cat-file --batch-all-objects --batch-check="%(objectname)" \
		--unordered
'

test_perf 'list blobs' '
	git cat-file --batch-all-objects --batch-check="%(objectname)" \
		--unordered --filter=object:type=blob
'

test_perf 'look up every file in HEAD' '
	git cat-file --batch-check <head-paths
'

test_done
