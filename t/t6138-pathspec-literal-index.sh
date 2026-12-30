#!/bin/sh

test_description='literal pathspec index correctness'

. ./test-lib.sh

PAD=$(printf "pad/%02d " $(test_seq 1 20))
deep=$(printf "d/%.0s" $(test_seq 1 68))
deep_file="${deep}leaf.txt"
long_file="long_$(printf "x%.0s" $(test_seq 1 100)).txt"

test_expect_success 'setup repository with >= 16 literal pathspecs' '
	mkdir -p b/sub dir/a foo foo-bar pad &&
	touch a b/c b/d b/sub/e b/sub/f dir/a/file.txt \
		foo/bar foo/barbaz foo/baz foo-bar/x "$long_file" &&
	for i in $PAD
	do
		touch "$i" || return 1
	done &&

	git add . &&
	blob=$(git hash-object -w --stdin </dev/null) &&
	git update-index --add --cacheinfo 100644,"$blob","$deep_file" &&
	git commit -q -m init &&
	head=$(git rev-parse HEAD) &&
	git update-index --add --cacheinfo 160000,"$head",submod &&
	git commit -q -m submod
'

test_expect_success 'ls-files matches files, directories, trailing slashes, and duplicates' '
	cat >expect <<-EOF &&
	b/c
	b/d
	b/sub/e
	b/sub/f
	foo/bar
	$(printf "pad/%02d\n" $(test_seq 1 20))
	EOF
	git ls-files -- $PAD b b/ b b/c foo/bar foo/bar/ >actual &&
	test_cmp expect actual &&
	git ls-files --error-unmatch -- $PAD b b/ b b/c foo/bar >actual &&
	test_cmp expect actual
'

test_expect_success 'ls-files --error-unmatch reports missing entry' '
	test_must_fail git ls-files --error-unmatch -- $PAD missing 2>err &&
	test_grep "did not match any file" err
'

test_expect_success 'ls-files handles trailing double slash via :(top)' '
	printf "pad/%02d\n" $(test_seq 1 20) >expect &&
	git ls-files -- $PAD ":(top)b//" >actual &&
	test_cmp expect actual &&
	git ls-files -- $PAD ":(top)submod//" >actual &&
	test_cmp expect actual &&
	test_must_fail git ls-files --error-unmatch -- $PAD ":(top)submod//"
'

test_expect_success 'ls-files handles gitlinks, files with trailing slash, and prefix confusion' '
	cat >expect <<-EOF &&
	foo-bar/x
	foo/bar
	$(printf "pad/%02d\n" $(test_seq 1 20))
	submod
	EOF
	git ls-files -- $PAD a/ submod submod/ submod/inner foo/bar foo-bar >actual &&
	test_cmp expect actual
'

test_expect_success 'ls-files handles empty pathspec (.) and duplicates' '
	git ls-files >expect &&
	git ls-files -- $PAD . a . >actual &&
	test_cmp expect actual &&
	git ls-files --error-unmatch -- $PAD . a . >actual &&
	test_cmp expect actual
'

test_expect_success 'ls-files handles deep (>64 levels) and long (>64 bytes) paths' '
	cat >expect <<-EOF &&
	$deep_file
	$long_file
	$(printf "pad/%02d\n" $(test_seq 1 20))
	EOF
	git ls-files -- $PAD "$deep_file" "$long_file" >actual &&
	test_cmp expect actual
'

test_expect_success 'ls-files handles nonzero prefix and common prefix' '
	rel_pad=$(printf "../pad/%02d " $(test_seq 1 20)) &&
	cat >expect <<-EOF &&
	c
	sub/e
	sub/f
	$(printf "../pad/%02d\n" $(test_seq 1 20))
	EOF
	git -C b ls-files -- $rel_pad c sub/ >actual &&
	test_cmp expect actual &&

	printf "pad/%02d\n" $(test_seq 1 20) >expect &&
	git ls-files -- $PAD >actual &&
	test_cmp expect actual &&
	git ls-files --error-unmatch -- $PAD >actual &&
	test_cmp expect actual
'

test_expect_success 'ls-files handles :(glob) without wildcards and :(exclude) fallback' '
	cat >expect <<-EOF &&
	b/sub/e
	b/sub/f
	foo/bar
	$(printf "pad/%02d\n" $(test_seq 1 20))
	EOF
	git ls-files -- $PAD ":(glob)foo/bar" ":(glob)b/sub/" >actual &&
	test_cmp expect actual &&

	cat >expect <<-EOF &&
	b/c
	b/sub/e
	b/sub/f
	$(printf "pad/%02d\n" $(test_seq 1 20))
	EOF
	git ls-files -- $PAD b ":!b/d" >actual &&
	test_cmp expect actual
'

test_expect_success 'ls-files handles many duplicate pathspecs' '
	dups=$(printf "b/c %.0s" $(test_seq 1 40)) &&
	echo b/c >expect &&
	git ls-files -- $dups >actual &&
	test_cmp expect actual
'

test_expect_success 'add --pathspec-from-file, diff, status, and rm work with indexed literal pathspecs' '
	test_when_finished "rm -f paths.nul && git reset -q HEAD -- foo/bar a && git checkout -- foo/bar a" &&
	echo changed >foo/bar &&
	echo changed >a &&

	printf "%s\0" $PAD foo/bar >paths.nul &&
	GIT_LITERAL_PATHSPECS=1 git add --pathspec-from-file=paths.nul --pathspec-file-nul &&

	echo foo/bar >expect &&
	git diff --cached --name-only >actual &&
	test_cmp expect actual &&

	git status --porcelain -- $PAD foo/bar >actual &&
	echo "M  foo/bar" >expect &&
	test_cmp expect actual &&

	git diff --name-only -- $PAD a >actual &&
	echo a >expect &&
	test_cmp expect actual &&

	git rm --cached -r -n -- $PAD b b/ foo/bar >actual &&
	test_grep "rm .b/c." actual &&
	test_grep "rm .foo/bar." actual &&
	test_grep "rm .pad/01." actual
'

test_expect_success 'tree-walk matches files, gitlinks, deep paths, and excludes' '
	cat >expect <<-EOF &&
	foo-bar/x
	foo/bar
	$(printf "pad/%02d\n" $(test_seq 1 20))
	submod
	EOF
	git ls-tree -r --name-only HEAD -- $PAD a/ submod submod/ submod/inner foo/bar foo-bar >actual &&
	test_cmp expect actual &&

	cat >expect <<-EOF &&
	$deep_file
	$(printf "pad/%02d\n" $(test_seq 1 20))
	EOF
	git ls-tree -r --name-only HEAD -- $PAD "$deep_file" >actual &&
	test_cmp expect actual &&

	git ls-tree -r --name-only HEAD >expect &&
	git ls-tree -r --name-only HEAD -- $PAD . >actual &&
	test_cmp expect actual &&

	echo submod >expect &&
	git diff-tree -r --name-only HEAD~1 HEAD -- $PAD submod >actual &&
	test_cmp expect actual &&

	cat >expect <<-EOF &&
	b/c
	b/sub/e
	b/sub/f
	$(printf "pad/%02d\n" $(test_seq 1 20))
	EOF
	git diff-tree --root -r --name-only --no-commit-id HEAD~1 -- $PAD b ":!b/d" >actual &&
	test_cmp expect actual
'

test_expect_success 'log and threaded grep handle indexed literal pathspecs' '
	git log --format=%s -- $PAD submod >actual &&
	test_write_lines submod init >expect &&
	test_cmp expect actual &&

	git log --format=%s -- $PAD "$deep_file" >actual &&
	test_write_lines init >expect &&
	test_cmp expect actual &&

	orig_head=$(git rev-parse HEAD) &&
	test_when_finished "git reset -q --hard $orig_head" &&
	echo needle >foo/bar &&
	git commit -q -m needle foo/bar &&
	echo "HEAD:foo/bar:needle" >expect &&
	git grep --threads=4 needle HEAD -- $PAD foo/bar >actual &&
	test_cmp expect actual
'

test_expect_success 'ls-tree show_recursive handles trailing slash and literal brackets' '
	mkdir -p "dir/[a]" &&
	touch "dir/[a]/file.txt" &&
	git add "dir/[a]/file.txt" &&
	git commit -q -m brackets &&

	git ls-tree -r --name-only HEAD -- $PAD "dir/[a]/file.txt" >actual &&
	test_grep "^dir/\[a\]/file.txt$" actual &&
	test_grep ! "^dir/a/file.txt$" actual &&

	cat >expect <<-EOF &&
	b/c
	b/d
	b/sub/e
	b/sub/f
	foo
	$(printf "pad/%02d\n" $(test_seq 1 20))
	EOF
	git ls-tree --name-only HEAD -- $PAD b b/sub/ foo >actual &&
	test_cmp expect actual &&

	cat >expect <<-EOF &&
	b
	b/c
	b/d
	b/sub
	b/sub/e
	b/sub/f
	foo
	foo/bar
	pad
	$(printf "pad/%02d\n" $(test_seq 1 20))
	EOF
	git ls-tree -t --name-only HEAD -- $PAD b b/sub/ foo/bar >actual &&
	test_cmp expect actual
'

test_expect_success 'ls-files -m filters correctly with indexed literal pathspecs' '
	echo changed >foo/bar &&
	echo changed >a &&
	echo foo/bar >expect &&
	git ls-files -m -- $PAD foo/bar >actual &&
	test_cmp expect actual &&
	git checkout -- foo/bar a
'

test_done
