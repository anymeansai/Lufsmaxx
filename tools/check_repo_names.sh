#!/usr/bin/env bash
# Repository guards for the store address and the business name. Both jobs in
# .github/workflows/build.yml run this one file, so the two jobs always check the same thing.
# Run it locally with:
#   bash tools/check_repo_names.sh
# It checks the checkout it lives in: the tracked files, plus untracked files that git does not
# ignore. It only reads files and never uses the network.
#
# 1. Store address. Every store call goes to https://store.anymeansaudio.com. The old store
#    address must not appear anywhere in the repository.
# 2. Business name. The business name is AnyMeans Audio. The old company name may appear only in
#    the two certificate names in .github/workflows/build.yml (APP_IDENTITY and
#    INSTALLER_IDENTITY): they must match the Developer ID certificates exactly.
#
# Neither search pattern below matches its own text, so this file passes its own checks.
# Exit 0: both guards pass. Exit 1: a guard found something, or git grep failed.

set -u

# The Apple team ID in the two certificate names. If new certificates come with another team ID,
# change it here, in APP_IDENTITY and INSTALLER_IDENTITY, and in the comment above
# "Import signing certificates" in .github/workflows/build.yml.
TEAM_ID=2UX2878V62

here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd) || exit 1
top=$(git -C "$here" rev-parse --show-toplevel) || { echo "::error::$here is not inside a git checkout"; exit 1; }
cd "$top" || exit 1

failed=0

# 1. Store address.
rc=0
git grep -n -I -i -E --untracked 'workers[.]dev' || rc=$?
if [ "$rc" -eq 0 ]; then
  echo "::error::The old store address is in the lines above; the store address is https://store.anymeansaudio.com"
  failed=1
elif [ "$rc" -ne 1 ]; then
  echo "::error::git grep failed (exit $rc)"
  failed=1
fi

# 2. Business name.
rc=0
hits=$(git grep -n -I -i -E --untracked 'self[i]at') || rc=$?
if [ "$rc" -gt 1 ]; then
  echo "::error::git grep failed (exit $rc)"
  failed=1
else
  allowed='^\.github/workflows/build\.yml:[0-9]+: +(APP_IDENTITY: "Developer ID Application|INSTALLER_IDENTITY: "Developer ID Installer): [^"]+ \('"$TEAM_ID"'\)"$'
  bad=$(printf '%s\n' "$hits" | grep -v -E "$allowed" | grep -v '^$' || true)
  if [ -n "$bad" ]; then
    printf '%s\n' "$bad"
    echo "::error::The old company name is in the lines above; the business name is AnyMeans Audio"
    failed=1
  fi
fi

if [ "$failed" -eq 0 ]; then
  echo "Store address and business name: no old names found"
fi
exit "$failed"
