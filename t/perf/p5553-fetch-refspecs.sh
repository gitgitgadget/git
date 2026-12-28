#!/bin/sh

test_description='filtering large batches of fetch refspecs'
. ./perf-lib.sh

test_perf_fresh_repo

# Lazy fetches pass one refspec per object. Repeat a local object ID so
# the ref map grows without having to create or transfer more objects.
test_expect_success 'prepare a batch of object IDs' '
	test_commit base &&
	oid=$(git rev-parse HEAD) &&
	test_seq 40000 | sed "s/.*/$oid/" >oids
'

test_perf 'fetch 40000 object IDs' '
	git fetch -q --dry-run --no-tags --stdin . <oids
'

test_perf 'fetch 40000 object IDs with one exclusion' '
	git fetch -q --dry-run --no-tags --stdin . "^refs/heads/*" <oids
'

# The exact names and trailing wildcards remove the first half of the
# topic branches. The leading wildcards instead match by suffix.
test_expect_success 'prepare a remote with 20000 refs' '
	branch=refs/heads/team/feature/topic/branch- &&
	git clone --bare --ref-format=reftable . server &&
	test_seq -f "create $branch%05d HEAD" 0 19999 |
	git -C server update-ref --stdin &&
	test_seq -f "^$branch%05d" 0 9999 >exact &&
	test_seq -f "^$branch%04d*" 0 999 >patterns &&
	test_seq -f "^*%04d" 0 999 >suffixes
'

test_perf 'fetch one ref with 10000 exact exclusions' '
	git fetch -q --dry-run --no-tags --stdin server HEAD <exact
'

test_perf 'fetch 20000 refs with two wildcard exclusions' '
	git fetch -q --dry-run --no-tags server \
		"refs/heads/team/*:refs/result/*" "^refs/heads/team/*0" \
		"^refs/heads/other/*"
'

test_perf 'fetch 20000 refs with 10000 exact exclusions' '
	git fetch -q --dry-run --no-tags --stdin server \
		"refs/heads/team/*:refs/result/*" <exact
'

test_perf 'fetch 20000 refs with 1000 wildcard exclusions' '
	git fetch -q --dry-run --no-tags --stdin server \
		"refs/heads/team/*:refs/result/*" <patterns
'

test_perf 'fetch 20000 refs with 1000 suffix exclusions' '
	git fetch -q --dry-run --no-tags --stdin server \
		"refs/heads/team/*:refs/result/*" <suffixes
'

# No two patterns share both literal lengths, and none match.
test_expect_success 'vary the lengths on either side of the wildcard' '
	prefix=x &&
	for i in $(test_seq 20)
	do
		suffix=y &&
		for j in $(test_seq 20)
		do
			echo "^$prefix*$suffix" &&
			suffix=${suffix}y || return 1
		done &&
		prefix=${prefix}x || return 1
	done >varied
'

test_perf 'fetch 20000 refs with 400 different wildcard lengths' '
	git fetch -q --dry-run --no-tags --stdin server \
		"refs/heads/team/*:refs/result/*" <varied
'

test_done
