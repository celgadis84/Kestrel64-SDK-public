#!/bin/sh
# Builds the documentation site into build-docs/ (open build-docs/index.html).
#   tools/build_docs.sh [--check]    --check: also list public functions without a comment
# Needs Python 3 with mkdocs (pip install mkdocs).
set -e
cd "$(dirname "$0")/.."
PY=${PYTHON:-python}
rm -rf docs/api docs/demos
$PY tools/k64demodocs.py demos docs/demos
$PY tools/k64apidoc.py include/k64 docs/api "$@" || [ -z "$1" ]
$PY -m mkdocs build -q
echo "site: build-docs/index.html"
