#!/bin/sh

test_description='git commit summary'

. ./test-lib.sh

test_expect_success 'setup' '
	test_seq 101 200 >file &&
	git add file &&
	git commit -m initial &&
	git tag initial
'

test_expect_success 'commit summary ignores rewrites' '
	git reset --hard initial &&
	test_seq 200 300 >file &&

	git diff --stat >diffstat &&
	git diff --stat --break-rewrites >diffstatrewrite &&

	# make sure this scenario is a detectable rewrite
	! test_cmp_bin diffstat diffstatrewrite &&

	git add file &&
	git commit -m second >actual &&

	grep "1 file" <actual >actual.total &&
	grep "1 file" <diffstat >diffstat.total &&
	test_cmp diffstat.total actual.total
'

install_rewrite_post_commit_hook () {
	test_hook "$@" post-commit <<-\EOF
	old=$(git rev-parse HEAD) &&
	git cat-file commit "$old" >"$old.raw" &&
	awk '!done && /^$/ { print "extra-header post-commit"; done = 1 } { print }' \
		"$old.raw" >"$old.new" &&
	new=$(git hash-object -t commit -w "$old.new") &&
	rm -f "$old.raw" "$old.new" &&
	git update-ref HEAD "$new" "$old"
	EOF
}

test_expect_success 'commit summary reflects HEAD rewritten by post-commit hook' '
	git reset --hard initial &&
	install_rewrite_post_commit_hook &&
	echo changed >file &&
	git add file &&
	git commit -m rewritten >actual &&
	short=$(git rev-parse --short HEAD) &&
	test_grep "^\[[^ ]* $short\] rewritten$" actual
'

test_expect_success 'commit summary reflects detached HEAD rewritten by post-commit hook' '
	orig_branch=$(git symbolic-ref HEAD) &&
	test_when_finished "git checkout -f ${orig_branch#refs/heads/}" &&
	git checkout --detach initial &&
	install_rewrite_post_commit_hook &&
	echo detached >file &&
	git add file &&
	git commit -m "detached rewritten" >actual &&
	short=$(git rev-parse --short HEAD) &&
	test_grep "^\[detached HEAD $short\] detached rewritten$" actual
'

test_expect_success 'commit summary reflects root commit rewritten by post-commit hook' '
	test_when_finished "rm -rf root-repo" &&
	git init root-repo &&
	install_rewrite_post_commit_hook -C root-repo &&
	echo hello >root-repo/file &&
	git -C root-repo add file &&
	git -C root-repo commit -m root >actual &&
	short=$(git -C root-repo rev-parse --short HEAD) &&
	test_grep "^\[[^ ]* (root-commit) $short\] root$" actual
'

test_expect_success 'commit summary reflects repacked HEAD rewritten by post-commit hook' '
	git reset --hard initial &&
	test_hook post-commit <<-\EOF &&
	old=$(git rev-parse HEAD) &&
	git cat-file commit "$old" >"$old.raw" &&
	awk '\''!done && /^$/ { print "extra-header repacked"; done = 1 } { print }'\'' \
		"$old.raw" >"$old.new" &&
	new=$(git hash-object -t commit -w "$old.new") &&
	rm -f "$old.raw" "$old.new" &&
	git update-ref HEAD "$new" "$old" &&
	git repack -ad -q
	EOF
	echo repacked >file &&
	git add file &&
	git commit -m repacked >actual &&
	short=$(git rev-parse --short HEAD) &&
	test_grep "^\[[^ ]* $short\] repacked$" actual
'

test_expect_success 'commit summary reflects cherry-pick rewritten by post-commit hook' '
	git reset --hard initial &&
	echo pickme >file &&
	git add file &&
	git commit -m pickme &&
	pick=$(git rev-parse HEAD) &&
	git reset --hard initial &&
	install_rewrite_post_commit_hook &&
	git cherry-pick "$pick" >actual &&
	short=$(git rev-parse --short HEAD) &&
	test_grep "^\[[^ ]* $short\] pickme$" actual
'

test_expect_success 'commit summary ignores child commit added by post-commit hook' '
	git reset --hard initial &&
	test_hook post-commit <<-\EOF &&
	old=$(git rev-parse HEAD) &&
	tree=$(git rev-parse HEAD^{tree}) &&
	child=$(git commit-tree "$tree" -p "$old" -m child) &&
	git update-ref HEAD "$child" "$old"
	EOF
	echo child-test >file &&
	git add file &&
	git commit -m parent >actual &&
	parent_short=$(git rev-parse --short HEAD^) &&
	test_grep "^\[[^ ]* $parent_short\] parent$" actual
'

test_expect_success 'commit summary ignores branch switch in post-commit hook' '
	git reset --hard initial &&
	orig_branch=$(git symbolic-ref HEAD) &&
	test_when_finished "git symbolic-ref HEAD $orig_branch" &&
	git branch -f other initial &&
	test_hook post-commit <<-\EOF &&
	git symbolic-ref HEAD refs/heads/other
	EOF
	echo branch-switch >file &&
	git add file &&
	git commit -m switched >actual &&
	orig_short=$(git rev-parse --short "$orig_branch") &&
	test_grep "^\[[^ ]* $orig_short\] switched$" actual
'

test_expect_success 'commit summary reflects merge commit rewritten by post-commit hook' '
	git reset --hard initial &&
	git branch -f side initial &&
	git checkout side &&
	echo side >side-file &&
	git add side-file &&
	git commit -m side &&
	git checkout - &&
	echo main >main-file &&
	git add main-file &&
	git commit -m main &&
	install_rewrite_post_commit_hook &&
	git merge --no-commit --no-ff side &&
	git commit -m "merge rewritten" >actual &&
	short=$(git rev-parse --short HEAD) &&
	test_grep "^\[[^ ]* $short\] merge rewritten$" actual
'

test_expect_success 'commit summary reflects rewritten HEAD in linked worktree' '
	git reset --hard initial &&
	test_when_finished "git worktree remove --force linked-wt" &&
	git worktree add -b wt-branch linked-wt initial &&
	install_rewrite_post_commit_hook &&
	echo wt >linked-wt/file &&
	git -C linked-wt add file &&
	git -C linked-wt commit -m "wt rewritten" >actual &&
	short=$(git -C linked-wt rev-parse --short HEAD) &&
	test_grep "^\[wt-branch $short\] wt rewritten$" actual
'

test_done
