#!/bin/bash

set -o pipefail

export PATH="$PATH:/opt/homebrew/bin"
excluded=$3
git=$(/usr/bin/xcrun --find git 2>/dev/null) || git=/usr/bin/git

worktree_stats() {
	"$git" --no-optional-locks -C "$1" status --porcelain=v2 --branch --ahead-behind \
		-z --untracked-files=all 2>/dev/null |
		(
			ahead=
			files=0
			tracked=0
			untracked=()
			base=HEAD
			while IFS= read -r -d '' entry; do
				case "$entry" in
				'# branch.oid (initial)')
					base=
					ahead=0
					;;
				'# branch.ab +'*)
					ahead=${entry#"# branch.ab +"}
					ahead=${ahead%% *}
					;;
				'# '*) ;;
				'? '*)
					files=$((files + 1))
					path=${entry:2}
					[ -f "$1/$path" ] || [ -L "$1/$path" ] || continue
					untracked+=("$path")
					;;
				*)
					files=$((files + 1))
					tracked=1
					if [[ $entry == '2 '* ]]; then
						IFS= read -r -d '' _ || exit 1
					fi
					;;
				esac
			done
			if [ -z "$ahead" ]; then
				ahead=$("$git" -C "$1" rev-list --count HEAD --not --remotes 2>/dev/null) || exit 1
			fi
			[ "$files" -gt 0 ] || [ "$ahead" -gt 0 ] || exit 0
			if ((${#untracked[@]})); then
				empty=$(mktemp -d) || exit 1
				trap 'rmdir "$empty"' EXIT
				for ((i = 0; i < ${#untracked[@]}; i += 128)); do
					"$git" --literal-pathspecs -C "$1" diff --no-index --numstat \
						--no-ext-diff --no-textconv "$empty" . -- "${untracked[@]:i:128}" 2>/dev/null ||
						[ "$?" -eq 1 ] || exit 1
				done
			fi
			if [ "$tracked" -ne 0 ]; then
				base=${base:-$("$git" -C "$1" hash-object -t tree --stdin </dev/null)} || exit 1
				"$git" --no-optional-locks -C "$1" diff \
					--numstat --no-ext-diff --no-textconv "$base" -- 2>/dev/null || exit 1
			fi
			printf 'files %s\nahead %s\n' "$files" "$ahead"
		)
}

repo_status() {
	if ! stats=$(worktree_stats "$1"); then
		printf '%s\0%s\0%s\0%s\0%s\0' "$2" unavailable 0 0 0
		return
	fi
	[ -n "$stats" ] || return 0

	read -r added removed files ahead < <(printf '%s\n' "$stats" | /usr/bin/awk '
    $1 == "files" { files = $2 }
    $1 == "ahead" { ahead = $2 }
    $1 ~ /^[0-9]+$/ { added += $1; removed += $2 }
    END { printf "%.0f %.0f %s %s\n", added, removed, files, ahead }
  ')
	printf '%s\0%s\0%s\0%s\0%s\0' "$2" "$added" "$removed" "$files" "$ahead"
}

if [ -d "$1" ]; then
	for repo in "$1"/*; do
		name=${repo##*/}
		[ "$name" != "$excluded" ] || continue
		[ -e "$repo/.git" ] || continue
		repo_status "$repo" "$name"
	done
else
	printf '%s\0%s\0%s\0%s\0%s\0' Code unavailable 0 0 0
fi

if [ -n "$2" ]; then
	repo_status "$2" chezmoi
fi
