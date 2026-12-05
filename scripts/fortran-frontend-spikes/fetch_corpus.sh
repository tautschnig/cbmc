#!/usr/bin/env bash
# Recreate the parser-evaluation corpus of section 6.1 of
# doc/architectural/fortran-frontend-plan.md at the pinned revisions.
# Usage: fetch_corpus.sh [DIR]   (default: $FORTRAN_CORPUS or ~/fortran-corpus)
# Needs git, curl, tar, unzip and sha256sum; uses about 0.7 GB of disk.
set -euo pipefail
HERE=$(cd "$(dirname "$0")" && pwd)
DIR=${1:-${FORTRAN_CORPUS:-$HOME/fortran-corpus}}
mkdir -p "$DIR"
cd "$DIR"

# clone_at DIR URL COMMIT [SPARSE-PATH]: shallow checkout of one commit.
clone_at() {
  local dir=$1 url=$2 commit=$3 sparse=${4:-}
  if [ -d "$dir/.git" ]; then
    echo "$dir: exists, checking revision"
  else
    git init -q "$dir"
    git -C "$dir" remote add origin "$url"
    if [ -n "$sparse" ]; then
      git -C "$dir" sparse-checkout set --cone "$sparse"
      git -C "$dir" fetch -q --depth 1 --filter=blob:none origin "$commit"
    else
      git -C "$dir" fetch -q --depth 1 origin "$commit"
    fi
    git -C "$dir" checkout -q FETCH_HEAD
  fi
  test "$(git -C "$dir" rev-parse HEAD)" = "$commit" \
    || { echo "$dir: not at $commit" >&2; exit 1; }
}

clone_at FCVS_95 https://github.com/gklimowicz/FCVS_95 \
  ce51bb43f8dc857ff8a2e60797ed92ae42417477
clone_at lapack https://github.com/Reference-LAPACK/lapack \
  dd5ca4f203c0f1c479ebf6b7d73f018f75843c7a
clone_at minpack-mod https://github.com/fortran-lang/minpack \
  c0b5aea9fcd2b83865af921a7a7e881904f8d3c2
clone_at stdlib https://github.com/fortran-lang/stdlib \
  4f03b3f4136daa013039c52132150cc72289b9cd
clone_at json-fortran https://github.com/jacobwilliams/json-fortran \
  b7d03d0c800d24cfed81594bb6bc5bc0e9bad882
clone_at fpm https://github.com/fortran-lang/fpm \
  d0db258bb68b3a563f345663267f05d353619b89
clone_at dataracebench https://github.com/llnl/dataracebench \
  e1bffc57f35f2751afea6c9379b5863e0b2abfd9
clone_at gcc-gfortran-tests https://github.com/gcc-mirror/gcc \
  7b9755c99e338d65f3f268922bf4651169f7ad04 gcc/testsuite/gfortran.dg

# fetch_checked URL FILE SHA256
fetch_checked() {
  if [ ! -f "$2" ]; then
    curl -fsSL -o "$2.part" "$1"
    mv "$2.part" "$2"
  fi
  echo "$3  $2" | sha256sum -c --quiet -
}

mkdir -p netlib/slatec netlib/slatec_chk netlib/minpack netlib/quadpack
fetch_checked https://www.netlib.org/slatec/slatec_src.tgz netlib/slatec.tgz \
  4c8c02fee905325ee4906bf8f7ece5593d895da3e5f208322f8aacea6d0eb9dc
fetch_checked https://www.netlib.org/slatec/slatec_chk.tgz \
  netlib/slatec_chk.tgz \
  a095f74665e165fa1a4bd3f9ab6a4573135e21b1d002c05607eb9394e1c0f2ca
tar -xzf netlib/slatec.tgz -C netlib/slatec
tar -xzf netlib/slatec_chk.tgz -C netlib/slatec_chk
# MINPACK and QUADPACK are fetched file by file; netlib-files.sha256
# lists the files and their checksums.
while read -r sum path; do
  fetch_checked "https://www.netlib.org/$path" "netlib/$path" "$sum"
done < "$HERE/netlib-files.sha256"

fetch_checked \
  https://vsl.cis.udel.edu/lib/archives/tacas2022/civl_tacas22.zip \
  civl_tacas22.zip \
  2b3b7f56a79c195e40d2b99985138201d51ca4e7f070f459332a3318d0955075
unzip -q -o civl_tacas22.zip 'civl_tacas22/examples/*'

echo "corpus ready in $DIR"
