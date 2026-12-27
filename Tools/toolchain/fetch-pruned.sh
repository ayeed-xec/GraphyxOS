#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors

# Fetch a pinned upstream tree without ever downloading the paths its VENDORS
# `prune` list names, and check that a checkout is still that tree. Sourced by
# llvm/fetch.sh and buildtools/fetch.sh, never run; the caller sets `root` to
# the repository root and sources Tools/ci/licence-policy.sh first.
#
#   fetch_pruned <name> <url> <tag> <commit> <dest> <refetch:0|1> [<prune>...]
#
# The owner's rule is that a pruned file is never downloaded, not even into
# the object store of a fetched tree (ADR-17, ADR-37). So the fetch is a
# partial clone without blobs (--filter=blob:none, depth 1), a non-cone
# sparse checkout leaves the pruned paths out before the first checkout, and
# the checkout then fetches only the blobs it writes. Afterwards the promisor
# remote points at a path that cannot exist, so nothing can fetch a pruned
# blob later. The commit and its trees are all present, so the commit id
# still pins every path, pruned ones included.
#
# A checkout passes check_pruned only if HEAD is the pinned commit, the
# sparse patterns are exactly the prune list, the only missing objects are
# the pruned blobs, git status is clean, no pruned path exists in the work
# tree and no file holds GNU-family licence text. Anything else is refused,
# never edited (--refetch fetches anew). Nothing here deletes files
# (AGENTS.md): a fetch goes into a new build/vendor-runs/<name>.* directory and
# moves into place, and a checkout it replaces moves to that run directory's
# replaced/. The run directories stay until the user removes them.

# shellcheck disable=SC2154 # `root` comes from the caller.

# The URL the promisor remote gets once the checkout is done: /dev/null is a
# file, so nothing can ever exist below it.
fetch_pruned_no_lazy=file:///dev/null/no-lazy-fetch

# sparse_patterns <prune>...: the non-cone sparse-checkout list, everything
# but the pruned paths, one pattern per line.
sparse_patterns() {
    local p
    printf '/*\n'
    for p in "$@"; do
        printf '!/%s\n' "$p"
    done
}

# ref_commit <url> <ref>: "tag <commit>" or "branch <commit>", what the ref names
# upstream, peeled if the tag is annotated. A tag is looked up first; a pin may also name a branch, which
# the fork's default branch does when the version pair it carries is not cut as
# a tag.
ref_commit() {
    local url=$1 tag=$2 sha ref plain=""
    while read -r sha ref; do
        case $ref in
            "refs/tags/$tag^{}")
                printf 'tag %s\n' "$sha"
                return 0
                ;;
            "refs/tags/$tag") plain=$sha ;;
        esac
    done < <(git ls-remote "$url" "refs/tags/$tag" "refs/tags/$tag^{}")
    if [ -n "$plain" ]; then
        printf 'tag %s\n' "$plain"
        return 0
    fi
    while read -r sha ref; do
        case $ref in
            "refs/heads/$tag")
                printf 'branch %s\n' "$sha"
                return 0
                ;;
        esac
    done < <(git ls-remote "$url" "refs/heads/$tag")
}

# branch_contains <url> <head> <commit> <dir>: whether the branch at <head> still
# has <commit> in its history. Only commit objects are fetched, into a new bare
# repository at <dir>; a server that sends files as well is refused, because
# they could be pruned ones.
branch_contains() {
    local url=$1 head=$2 commit=$3 dir=$4 types
    git init -q --bare "$dir"
    git -C "$dir" fetch -q --no-tags --filter=tree:0 "$url" "$head" || return 1
    types=$(git -C "$dir" cat-file --batch-all-objects --batch-check='%(objecttype)' | LC_ALL=C sort -u)
    if [ "$types" != commit ]; then
        echo "error: $url sent more than the commits of $head" >&2
        return 1
    fi
    git -C "$dir" merge-base --is-ancestor "$commit" "$head" 2>/dev/null
}

# check_pruned <dir> <commit> [<prune>...]: whether <dir> is the pinned tree
# without the pruned blobs; every difference is printed on stderr.
check_pruned() {
    local dir=$1 commit=$2 p oid line missing want_missing status=0
    shift 2
    if [ ! -d "$dir/.git" ] || [ "$(git -C "$dir" rev-parse HEAD 2>/dev/null)" != "$commit" ]; then
        echo "error: ${dir#"$root"/} is not a checkout of $commit" >&2
        return 1
    fi
    if [ "$(git -C "$dir" config core.sparseCheckout)" != true ] ||
        [ "$(git -C "$dir" sparse-checkout list)" != "$(sparse_patterns "$@")" ]; then
        echo "error: ${dir#"$root"/}: the sparse checkout does not leave out exactly the pruned paths" >&2
        status=1
    fi
    if [ "$(git -C "$dir" config remote.origin.url)" != "$fetch_pruned_no_lazy" ]; then
        echo "error: ${dir#"$root"/}: its promisor remote could still fetch a pruned blob" >&2
        status=1
    fi
    # The trees name each pruned blob without holding it; rev-list with
    # --missing never fetches, and lists every object the commit reaches.
    want_missing=$(for p in "$@"; do
        oid=$(git -C "$dir" rev-parse --verify --quiet "HEAD:$p") || {
            echo "error: prune path $p is not in $commit" >&2
            return 1
        }
        printf '?%s\n' "$oid"
    done | LC_ALL=C sort -u)
    missing=$(git -C "$dir" rev-list --objects --missing=print HEAD |
        while IFS= read -r line; do
            if [[ $line == '?'* ]]; then printf '%s\n' "$line"; fi
        done | LC_ALL=C sort -u)
    if [ "$missing" != "$want_missing" ]; then
        echo "error: ${dir#"$root"/}: the objects missing from it are not exactly the pruned blobs" >&2
        echo "  missing: ${missing//$'\n'/ }" >&2
        echo "  pruned:  ${want_missing//$'\n'/ }" >&2
        status=1
    fi
    if [ -n "$(git -C "$dir" status --porcelain --ignored)" ]; then
        echo "error: ${dir#"$root"/} differs from $commit:" >&2
        git -C "$dir" status --porcelain --ignored >&2
        status=1
    fi
    for p in "$@"; do
        if [ -e "$dir/$p" ] || [ -L "$dir/$p" ]; then
            echo "error: ${dir#"$root"/}: pruned path $p is present" >&2
            status=1
        fi
    done
    # The blobs present are the checked-out files (the missing set above is
    # exactly the pruned ones), so the work tree scan covers every blob.
    licence_scan_tree "$dir" || {
        echo "error: ${dir#"$root"/} holds GNU-family licence text; prune it in VENDORS (ADR-17)" >&2
        status=1
    }
    return "$status"
}

fetch_pruned() {
    local name=$1 url=$2 tag=$3 commit=$4 dest=$5 refetch=$6 runs run fresh p kind peeled
    shift 6
    for p in "$@"; do
        # The path becomes a sparse-checkout pattern; a glob or escape
        # character would mean something else there.
        [[ $p =~ ^[A-Za-z0-9._+/-]+$ ]] || {
            echo "error: $name: prune path '$p' has a character a sparse pattern would read as syntax" >&2
            return 1
        }
    done

    if [ "$refetch" -eq 0 ] && [ -e "$dest" ]; then
        if check_pruned "$dest" "$commit" "$@"; then
            echo "fetch $name: already at ${commit:0:12}"
            return 0
        fi
        echo "error: ${dest#"$root"/} is not the pinned, pruned tree; run with --refetch" >&2
        return 1
    fi

    runs="$root/build/vendor-runs"
    mkdir -p "$runs"
    run=$(mktemp -d "$runs/$name.XXXXXX")

    # The pin cannot claim a release it is not. A tag must name the pinned commit
    # upstream. A branch grows, so it must hold the commit: new commits on top do
    # not matter, a rewritten branch that dropped it does.
    kind="" peeled=""
    read -r kind peeled < <(ref_commit "$url" "$tag") || true
    if [ "$peeled" != "$commit" ]; then
        if [ "$kind" != branch ]; then
            echo "error: $name ref $tag is ${peeled:-<missing>} upstream, the pin is $commit" >&2
            return 1
        fi
        if ! branch_contains "$url" "$peeled" "$commit" "$run/history"; then
            echo "error: $name branch $tag is at $peeled upstream and does not hold the pin $commit" >&2
            return 1
        fi
        echo "fetch $name: branch $tag has moved on to ${peeled:0:12} and still holds the pin"
    fi

    fresh=$run/tree
    echo "fetch $name: $tag at ${commit:0:12} into ${fresh#"$root"/}, without blobs"
    git init -q "$fresh"
    git -C "$fresh" remote add origin "$url"
    git -C "$fresh" config remote.origin.promisor true
    git -C "$fresh" config extensions.partialClone origin
    git -C "$fresh" fetch -q --filter=blob:none --depth 1 origin "$commit"
    sparse_patterns "$@" | git -C "$fresh" sparse-checkout set --no-cone --stdin
    git -C "$fresh" checkout -q --detach "$commit"
    git -C "$fresh" config remote.origin.url "$fetch_pruned_no_lazy"
    check_pruned "$fresh" "$commit" "$@" || return 1
    # Between the two moves the destination does not exist; a crash there
    # leaves both trees in $run, and the next run simply fetches again.
    if [ -e "$dest" ]; then
        mv -T "$dest" "$run/replaced"
        echo "fetch $name: moved the previous ${dest#"$root"/} to ${run#"$root"/}/replaced"
    fi
    mkdir -p "$(dirname "$dest")"
    mv -T "$fresh" "$dest"
    echo "fetch $name: $tag at ${commit:0:12}, ${#} pruned paths never downloaded"
}
