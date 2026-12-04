#!/bin/env bash
set -euo pipefail

find . -type f -name '*.o' -delete
find . -type f -name '*.a' -delete
find . -type f -name '*.so' -delete
find . -type f -name '*.so.*' -delete
find . -type f -name '*.la' -delete
find . -type f -name '*.iso' -delete

rm -rf iso