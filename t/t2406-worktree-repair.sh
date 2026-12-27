#!/bin/sh

test_description='test git worktree repair'

. ./test-lib.sh

test_expect_success setup '
	test_commit init
'

test_expect_success 'skip missing worktree' '
	test_when_finished "git worktree prune" &&
	git worktree add --detach missing &&
	rm -rf missing &&
	git worktree repair >out 2>err &&
	test_must_be_empty out &&
	test_must_be_empty err
'

test_expect_success 'worktree path not directory' '
	test_when_finished "git worktree prune" &&
	git worktree add --detach notdir &&
	rm -rf notdir &&
	>notdir &&
	test_must_fail git worktree repair >out 2>err &&
	test_must_be_empty out &&
	test_grep "not a directory" err
'

test_expect_success "don't clobber .git repo" '
	test_when_finished "rm -rf repo && git worktree prune" &&
	git worktree add --detach repo &&
	rm -rf repo &&
	test_create_repo repo &&
	test_must_fail git worktree repair >out 2>err &&
	test_must_be_empty out &&
	test_grep "\.git is not a file" err
'

test_corrupt_gitfile () {
	butcher=$1 &&
	problem=$2 &&
	repairdir=${3:-.} &&
	test_when_finished 'rm -rf corrupt && git worktree prune' &&
	git worktree add --detach corrupt &&
	git -C corrupt rev-parse --absolute-git-dir >expect &&
	eval "$butcher" &&
	git -C "$repairdir" worktree repair "$(pwd -P)/corrupt" 2>err &&
	test_grep "$problem" err &&
	git -C corrupt rev-parse --absolute-git-dir >actual &&
	test_cmp expect actual
}

test_expect_success 'repair missing .git file' '
	test_corrupt_gitfile "rm -f corrupt/.git" "\.git file broken"
'

test_expect_success 'repair missing .git file without specifying path' '
	test_when_finished "rm -rf corrupt && git worktree prune" &&
	git worktree add --detach corrupt &&
	git -C corrupt rev-parse --absolute-git-dir >expect &&
	rm -f corrupt/.git &&
	git worktree repair 2>err &&
	test_grep "\.git file broken" err &&
	git -C corrupt rev-parse --absolute-git-dir >actual &&
	test_cmp expect actual
'

test_expect_success 'repair bogus .git file' '
	test_corrupt_gitfile "echo \"bogus\" >corrupt/.git" \
		"\.git file broken"
'

test_expect_success 'repair bogus .git file without specifying path' '
	test_when_finished "rm -rf corrupt && git worktree prune" &&
	git worktree add --detach corrupt &&
	git -C corrupt rev-parse --absolute-git-dir >expect &&
	echo "bogus" >corrupt/.git &&
	git worktree repair 2>err &&
	test_grep "\.git file broken" err &&
	git -C corrupt rev-parse --absolute-git-dir >actual &&
	test_cmp expect actual
'

test_expect_success 'repair out of reference .git file' '
	test_corrupt_gitfile "echo \"gitdir: /nowhere\" >corrupt/.git" \
		"\.git file incorrect"
'

test_expect_success 'repair incorrect .git file' '
	test_when_finished "rm -rf other && git worktree prune" &&
	test_create_repo other &&
	other=$(git -C other rev-parse --absolute-git-dir) &&
	test_corrupt_gitfile "echo \"gitdir: $other\" >corrupt/.git" \
		"\.git file incorrect"
'

test_expect_success 'repair .git file from main/.git' '
	test_corrupt_gitfile "rm -f corrupt/.git" "\.git file broken" .git
'

test_expect_success 'repair .git file from linked worktree' '
	test_when_finished "rm -rf other && git worktree prune" &&
	git worktree add --detach other &&
	test_corrupt_gitfile "rm -f corrupt/.git" "\.git file broken" other
'

test_expect_success 'repair .git file from bare.git' '
	test_when_finished "rm -rf bare.git corrupt && git worktree prune" &&
	git clone --bare . bare.git &&
	git -C bare.git worktree add --detach ../corrupt &&
	git -C corrupt rev-parse --absolute-git-dir >expect &&
	rm -f corrupt/.git &&
	git -C bare.git worktree repair &&
	git -C corrupt rev-parse --absolute-git-dir >actual &&
	test_cmp expect actual
'

test_expect_success 'repair does not leave duplicate gitdir entry' '
	test_when_finished "rm -rf wt1 wt2 && git worktree prune" &&
	git worktree add --detach wt1 &&
	git worktree add --detach wt2 &&
	rm -rf wt1 &&
	mv wt2 wt1 &&
	git worktree repair wt1 2>err &&
	test_grep "gitdir incorrect" err &&
	echo "$(pwd -P)/wt1/.git" >expect &&
	test_cmp expect .git/worktrees/wt2/gitdir &&
	echo "gitdir: $(pwd -P)/.git/worktrees/wt2" >expect &&
	test_cmp expect wt1/.git &&
	test_path_is_dir .git/worktrees/wt1 &&
	test_path_is_missing .git/worktrees/wt1/gitdir &&
	git worktree prune &&
	test_path_is_dir .git/worktrees/wt2
'

test_expect_success 'skip updating unrelated .git file if user intent is not clear' '
	test_when_finished "rm -rf corrupt gitdir && git worktree prune" &&
	git worktree add --detach corrupt &&
	rm -rf corrupt &&
	git init --separate-git-dir=gitdir corrupt &&
	cat corrupt/.git >expect &&
	test_must_fail git worktree repair 2>err &&
	test_cmp expect corrupt/.git &&
	test_grep "unrelated \.git file" err
'

test_expect_success 'skip updating unrelated .git file and keep subsequent repair possible' '
	test_when_finished "rm -rf wt1 wt2 && git worktree prune && git branch -D wt1 wt2" &&
	git worktree add wt1 &&
	touch wt1/1 &&
	git -C wt1 add 1 &&
	git -C wt1 commit -m commit-wt1 &&
	git worktree add wt2 &&
	touch wt2/2 &&
	git -C wt2 add 2 &&
	git -C wt2 commit -m commit-wt2 &&

	rm -rf wt2 &&
	echo "gitdir: $(pwd -P)/.git/worktrees/wt1" >expect &&
	test_cmp expect wt1/.git &&
	mv wt1 wt2 &&
	test_must_fail git worktree repair &&
	test_cmp expect wt2/.git &&
	git worktree repair wt2 &&
	test_cmp expect wt2/.git &&
	echo "$(pwd -P)/wt2/.git" >expect &&
	test_cmp .git/worktrees/wt1/gitdir expect &&

	rm -rf wt2 &&
	git worktree prune &&
	git worktree add wt1 &&
	git worktree add wt2 &&

	rm -rf wt1 &&
	echo "gitdir: $(pwd -P)/.git/worktrees/wt2" >expect &&
	test_cmp expect wt2/.git &&
	mv wt2 wt1 &&
	test_must_fail git worktree repair &&
	test_cmp expect wt1/.git &&
	git worktree repair wt1 &&
	test_cmp expect wt1/.git &&
	echo "$(pwd -P)/wt1/.git" >expect &&
	test_cmp .git/worktrees/wt2/gitdir expect
'

test_expect_success 'do not infer gitdir by . and .. in .git file' '
	test_when_finished "rm -rf wt && git worktree prune" &&
	git worktree add --detach wt &&

	rm -f .git/worktrees/gitdir &&
	echo "gitdir: $(pwd -P)/.git/worktrees/." >wt/.git &&
	cat .git/worktrees/wt/gitdir >expect &&
	git worktree repair wt 2>err &&
	test_path_is_missing .git/worktrees/gitdir &&
	test_cmp expect .git/worktrees/wt/gitdir &&
	echo "gitdir: $(pwd -P)/.git/worktrees/wt" >expect &&
	test_cmp expect wt/.git &&
	test_grep "\.git file incorrect" err &&

	rm -f .git/gitdir &&
	echo "gitdir: $(pwd -P)/.git/worktrees/.." >wt/.git &&
	cat .git/worktrees/wt/gitdir >expect &&
	git worktree repair wt 2>err &&
	test_path_is_missing .git/gitdir &&
	test_cmp expect .git/worktrees/wt/gitdir &&
	echo "gitdir: $(pwd -P)/.git/worktrees/wt" >expect &&
	test_cmp expect wt/.git &&
	test_grep "\.git file incorrect" err
'

test_expect_success 'invalid worktree path' '
	test_must_fail git worktree repair /notvalid >out 2>err &&
	test_must_be_empty out &&
	test_grep "not a valid path" err
'

test_expect_success 'repo not found; .git not file' '
	test_when_finished "rm -rf not-a-worktree" &&
	test_create_repo not-a-worktree &&
	test_must_fail git worktree repair not-a-worktree >out 2>err &&
	test_must_be_empty out &&
	test_grep "\.git is not a file" err
'

test_expect_success 'repo not found; .git not referencing repo' '
	test_when_finished "rm -rf side not-a-repo && git worktree prune" &&
	git worktree add --detach side &&
	sed s,\.git/worktrees/side$,not-a-repo, side/.git >side/.newgit &&
	mv side/.newgit side/.git &&
	mkdir not-a-repo &&
	rm -rf .git/worktrees/side &&
	test_must_fail git worktree repair side 2>err &&
	test_grep "\.git file does not reference a repository" err
'

test_expect_success 'repo not found; .git file broken' '
	test_when_finished "rm -rf orig moved && git worktree prune" &&
	git worktree add --detach orig &&
	echo /invalid >orig/.git &&
	mv orig moved &&
	test_must_fail git worktree repair moved >out 2>err &&
	test_must_be_empty out &&
	test_grep "unable to locate repository; \.git file broken" err
'

test_expect_success 'repair broken gitdir' '
	test_when_finished "rm -rf orig moved && git worktree prune" &&
	git worktree add --detach orig &&
	sed s,orig/\.git$,moved/.git, .git/worktrees/orig/gitdir >expect &&
	rm .git/worktrees/orig/gitdir &&
	mv orig moved &&
	git worktree repair moved 2>err &&
	test_cmp expect .git/worktrees/orig/gitdir &&
	test_grep "gitdir unreadable" err
'

test_expect_success 'repair incorrect gitdir' '
	test_when_finished "rm -rf orig moved && git worktree prune" &&
	git worktree add --detach orig &&
	sed s,orig/\.git$,moved/.git, .git/worktrees/orig/gitdir >expect &&
	mv orig moved &&
	git worktree repair moved 2>err &&
	test_cmp expect .git/worktrees/orig/gitdir &&
	test_grep "gitdir incorrect" err
'

test_expect_success 'repair gitdir (implicit) from linked worktree' '
	test_when_finished "rm -rf orig moved && git worktree prune" &&
	git worktree add --detach orig &&
	sed s,orig/\.git$,moved/.git, .git/worktrees/orig/gitdir >expect &&
	mv orig moved &&
	git -C moved worktree repair 2>err &&
	test_cmp expect .git/worktrees/orig/gitdir &&
	test_grep "gitdir incorrect" err
'

test_expect_success 'unable to repair gitdir (implicit) from main worktree' '
	test_when_finished "rm -rf orig moved && git worktree prune" &&
	git worktree add --detach orig &&
	cat .git/worktrees/orig/gitdir >expect &&
	mv orig moved &&
	git worktree repair 2>err &&
	test_cmp expect .git/worktrees/orig/gitdir &&
	test_must_be_empty err
'

test_expect_success 'repair multiple gitdir files' '
	test_when_finished "rm -rf orig1 orig2 moved1 moved2 &&
		git worktree prune" &&
	git worktree add --detach orig1 &&
	git worktree add --detach orig2 &&
	sed s,orig1/\.git$,moved1/.git, .git/worktrees/orig1/gitdir >expect1 &&
	sed s,orig2/\.git$,moved2/.git, .git/worktrees/orig2/gitdir >expect2 &&
	mv orig1 moved1 &&
	mv orig2 moved2 &&
	git worktree repair moved1 moved2 2>err &&
	test_cmp expect1 .git/worktrees/orig1/gitdir &&
	test_cmp expect2 .git/worktrees/orig2/gitdir &&
	test_grep "gitdir incorrect:.*orig1/gitdir$" err &&
	test_grep "gitdir incorrect:.*orig2/gitdir$" err
'

test_expect_success 'repair moved main and linked worktrees' '
	test_when_finished "rm -rf main side mainmoved sidemoved" &&
	test_create_repo main &&
	test_commit -C main init &&
	git -C main worktree add --detach ../side &&
	sed "s,side/\.git$,sidemoved/.git," \
		main/.git/worktrees/side/gitdir >expect-gitdir &&
	sed "s,main/.git/worktrees/side$,mainmoved/.git/worktrees/side," \
		side/.git >expect-gitfile &&
	mv main mainmoved &&
	mv side sidemoved &&
	git -C mainmoved worktree repair ../sidemoved &&
	test_cmp expect-gitdir mainmoved/.git/worktrees/side/gitdir &&
	test_cmp expect-gitfile sidemoved/.git
'

test_expect_success 'repair copied main and linked worktrees' '
	test_when_finished "rm -rf orig dup" &&
	mkdir -p orig &&
	git -C orig init main &&
	test_commit -C orig/main nothing &&
	git -C orig/main worktree add ../linked &&
	cp orig/main/.git/worktrees/linked/gitdir orig/main.expect &&
	cp orig/linked/.git orig/linked.expect &&
	cp -R orig dup &&
	sed "s,orig/linked/\.git$,dup/linked/.git," orig/main.expect >dup/main.expect &&
	sed "s,orig/main/\.git/worktrees/linked$,dup/main/.git/worktrees/linked," \
		orig/linked.expect >dup/linked.expect &&
	git -C dup/main worktree repair ../linked &&
	test_cmp orig/main.expect orig/main/.git/worktrees/linked/gitdir &&
	test_cmp orig/linked.expect orig/linked/.git &&
	test_cmp dup/main.expect dup/main/.git/worktrees/linked/gitdir &&
	test_cmp dup/linked.expect dup/linked/.git
'

test_expect_success 'repair worktree with relative path with missing gitfile' '
	test_when_finished "rm -rf main wt" &&
	test_create_repo main &&
	git -C main config worktree.useRelativePaths true &&
	test_commit -C main init &&
	git -C main worktree add --detach ../wt &&
	rm wt/.git &&
	test_path_is_missing wt/.git &&
	git -C main worktree repair &&
	echo "gitdir: ../main/.git/worktrees/wt" >expect &&
	test_cmp expect wt/.git
'

test_expect_success 'repair absolute to relative from side worktree' '
	test_when_finished "rm -rf main side" &&
	test_create_repo main &&
	test_commit -C main init &&
	git -C main worktree add --detach ../side &&
	echo "../../../../side/.git" >expect-gitdir &&
	echo "gitdir: ../main/.git/worktrees/side" >expect-gitfile &&
	git -C main worktree repair --relative-paths ../side 2>main/err &&
	test_grep "gitdir absolute/relative path mismatch" main/err &&
	test_cmp expect-gitdir main/.git/worktrees/side/gitdir &&
	test_cmp expect-gitfile side/.git
'

test_expect_success 'repair relative to absolute from side worktree' '
	test_when_finished "rm -rf main side" &&
	test_create_repo main &&
	test_commit -C main init &&
	git -C main worktree add --relative-paths --detach ../side &&
	echo "$(pwd)/side/.git" >expect-gitdir &&
	echo "gitdir: $(pwd)/main/.git/worktrees/side" >expect-gitfile &&
	git -C main worktree repair ../side 2>main/err &&
	test_grep "gitdir absolute/relative path mismatch" main/err &&
	test_cmp expect-gitdir main/.git/worktrees/side/gitdir &&
	test_cmp expect-gitfile side/.git
'

test_expect_success 'repair absolute to relative from main worktree' '
	test_when_finished "rm -rf main side" &&
	test_create_repo main &&
	git -C main config worktree.useRelativePaths false &&
	test_commit -C main init &&
	git -C main worktree add --detach ../side &&
	echo "../../../../side/.git" >expect-gitdir &&
	echo "gitdir: ../main/.git/worktrees/side" >expect-gitfile &&
	git -C main config worktree.useRelativePaths true &&
	git -C main worktree repair 2>main/err &&
	test_grep "\.git file absolute/relative path mismatch" main/err &&
	test_cmp expect-gitdir main/.git/worktrees/side/gitdir &&
	test_cmp expect-gitfile side/.git
'

test_expect_success 'repair relative to absolute from main worktree' '
	test_when_finished "rm -rf main side" &&
	test_create_repo main &&
	git -C main config worktree.useRelativePaths true &&
	test_commit -C main init &&
	git -C main worktree add --detach ../side &&
	echo "$(pwd)/side/.git" >expect-gitdir &&
	echo "gitdir: $(pwd)/main/.git/worktrees/side" >expect-gitfile &&
	git -C main config worktree.useRelativePaths false &&
	git -C main worktree repair 2>main/err &&
	test_grep "\.git file absolute/relative path mismatch" main/err &&
	test_cmp expect-gitdir main/.git/worktrees/side/gitdir &&
	test_cmp expect-gitfile side/.git
'

test_done
