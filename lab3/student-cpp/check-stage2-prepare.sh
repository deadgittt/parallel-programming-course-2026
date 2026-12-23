#!/usr/bin/env bash
# проверяем подготовку запросов и сборку ответа одного поиска
set -euo pipefail
cd "$(dirname "$0")"

mkdir -p out
"${CXX:-g++}" -std=c++20 -O2 -Wall -Wextra -pthread -Isrc \
    tools/stage2_prepare_check.cpp src/kit.cpp -o out/stage2_prepare_check
out/stage2_prepare_check
