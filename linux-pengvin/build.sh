#!/bin/sh
# Builds build/drift-smoke.so (Linux x86-64, C++20). Needs: g++ >= 12, glslangValidator, spirv-val, python3, Vulkan headers.
# SPIR-V is regenerated from shaders/fumee_vk.hlsl; run shaders/port.py first only to re-derive that file from the Windows fumee.hlsl.
set -e
cd "$(dirname "$0")"
mkdir -p build gen
python3 -I shaders/compile_shaders.py > /dev/null

g++ -std=c++20 -O2 -fPIC -shared -fvisibility=hidden -fvisibility-inlines-hidden -fno-gnu-unique -pthread \
    -Wall -Wextra -Wno-missing-field-initializers -Wno-misleading-indentation -Iinclude -Isrc \
    src/mod.cpp src/game.cpp src/game_tick.cpp src/engine.cpp src/engine_sim.cpp src/engine_rec.cpp \
    -Wl,-z,defs,-z,now,-z,relro -ldl -o build/drift-smoke.so
echo "built build/drift-smoke.so ($(stat -c %s build/drift-smoke.so) bytes)"
