#!/bin/sh
# P7f の突き合わせ用: 確認フローの試しのリポを作る (TS 版の confirm_testing.mjs と C++ 版の release_confirm_test が同じものを使う)。
#   confirm_repos.sh init <root> [build]   origin.git (bare)・<root>/Concordia (main)・<root>/develop/Concordia (develop) を作る。
#                                          build を付けると develop の package.json に build の script を入れる
#   confirm_repos.sh diverge <root>        origin の main に直接 1 つ積む (ff できなくする)
#   confirm_repos.sh advance <root>        origin の develop に 1 つ積む (確認開始の後に develop が動いた)
#   confirm_repos.sh dirty <dir>           作業ツリーに未コミットの変更を置く
#   confirm_repos.sh fake-npm <dir>        <dir>/npm に偽の npm を置く (呼ばれた cwd と引数を $FAKE_NPM_LOG に足す。
#                                          $FAKE_NPM_FAIL があれば run build でそれを stderr に出して 1 で終わる)
# 日付・名前・設定を固定するので、どちらの側で作っても commit の SHA は同じになる。
set -eu
export GIT_CONFIG_NOSYSTEM=1 GIT_CONFIG_GLOBAL=/dev/null
export GIT_AUTHOR_NAME=parity GIT_AUTHOR_EMAIL=parity@example.invalid GIT_COMMITTER_NAME=parity GIT_COMMITTER_EMAIL=parity@example.invalid

commit() {
	# $1 = 作業ツリー, $2 = 日付 (epoch 秒), $3 = 題
	GIT_AUTHOR_DATE="$2 +0000" GIT_COMMITTER_DATE="$2 +0000" git -C "$1" -c commit.gpgsign=false commit -q -m "$3"
}

op="$1"
target="$2"
case "$op" in
init)
	mkdir -p "$target"
	git init -q --bare -b main "$target/origin.git"
	git clone -q "$target/origin.git" "$target/seed" 2>/dev/null
	git -C "$target/seed" checkout -q -b main
	printf '{"name":"concordia"}\n' > "$target/seed/package.json"
	git -C "$target/seed" add package.json
	commit "$target/seed" 1765670000 "main の始まり"
	git -C "$target/seed" push -q origin main
	git -C "$target/seed" checkout -q -b develop
	if [ "${3:-}" = "build" ]; then
		printf '{"name":"concordia","scripts":{"build":"tsc"}}\n' > "$target/seed/package.json"
	fi
	printf 'feature\n' > "$target/seed/feature.txt"
	git -C "$target/seed" add -A
	commit "$target/seed" 1765670100 "develop に入った変更"
	git -C "$target/seed" push -q origin develop
	rm -rf "$target/seed"
	git clone -q -b main "$target/origin.git" "$target/Concordia"
	mkdir -p "$target/develop"
	git clone -q -b main "$target/origin.git" "$target/develop/Concordia"
	;;
diverge | advance)
	branch=main
	stamp=1765670200
	[ "$op" = "advance" ] && branch=develop && stamp=1765670300
	git clone -q -b "$branch" "$target/origin.git" "$target/extra"
	printf '%s\n' "$op" > "$target/extra/$op.txt"
	git -C "$target/extra" add -A
	commit "$target/extra" "$stamp" "$op"
	git -C "$target/extra" push -q origin "$branch"
	rm -rf "$target/extra"
	;;
dirty)
	printf 'wip\n' > "$target/wip.txt"
	;;
fake-npm)
	mkdir -p "$target"
	cat > "$target/npm" <<'EOF'
#!/bin/sh
printf '%s|%s\n' "$(basename "$PWD")" "$*" >> "$FAKE_NPM_LOG"
if [ "$*" = "run build" ] && [ -n "${FAKE_NPM_FAIL:-}" ]; then
	printf '%s\n' "$FAKE_NPM_FAIL" >&2
	exit 1
fi
exit 0
EOF
	chmod +x "$target/npm"
	# Windows では npm.cmd が呼ばれる
	printf '@sh "%%~dp0npm" %%*\r\n' > "$target/npm.cmd"
	;;
*)
	echo "unknown op: $op" >&2
	exit 2
	;;
esac
