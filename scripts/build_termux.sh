#!/usr/bin/env bash
set -euo pipefail

# Build script untuk menjalankan Simulacrum (simulacrum-agent) secara lokal
# di Android Termux dengan backend llama.cpp (model GGUF offline).

REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BUILD_DIR="${REPO_ROOT}/build-termux"

if command -v pkg >/dev/null 2>&1; then
    echo "[1/4] Memasang dependensi Termux..."
    pkg update -y
    pkg install -y clang cmake ninja git pkg-config ncurses libcurl nlohmann-json
else
    echo "[1/4] Perintah 'pkg' tidak ditemukan (bukan Termux?). Melewati instalasi paket."
fi

echo "[2/4] Menginisialisasi submodule third-party/llama.cpp (shallow)..."
cd "${REPO_ROOT}"
git submodule update --init --depth 1 third-party/llama.cpp

echo "[3/4] Mengonfigurasi CMake (llama.cpp + Termux ARM64-safe flags)..."
cmake -S "${REPO_ROOT}" -B "${BUILD_DIR}" -G Ninja \
    -DCMAKE_BUILD_TYPE=Release \
    -DMACHINA_ENABLE_LLAMA_CPP=ON \
    -DMACHINA_ENABLE_OPENAI_API=ON \
    -DMACHINA_BUILD_TESTS=OFF \
    -DGGML_NATIVE=OFF \
    -DGGML_OPENMP=OFF \
    -DGGML_LLAMAFILE=OFF \
    -DGGML_RPC=OFF

JOBS=2
if command -v nproc >/dev/null 2>&1; then
    CORES="$(nproc)"
    if [ "${CORES}" -ge 4 ]; then
        JOBS=4
    elif [ "${CORES}" -ge 2 ]; then
        JOBS="${CORES}"
    else
        JOBS=1
    fi
fi

echo "[4/4] Membangun target simulacrum-agent (-j${JOBS})..."
cmake --build "${BUILD_DIR}" --target simulacrum-agent -j"${JOBS}"

mkdir -p "${REPO_ROOT}/models"

echo ""
echo "================================================================"
echo " Build selesai!"
echo " Binary : ${BUILD_DIR}/apps/agent/simulacrum-agent"
echo " Config : ${REPO_ROOT}/config/llm.local.gguf.json"
echo ""
echo " Langkah selanjutnya:"
echo " 1. Taruh model GGUF (mis. Qwen2.5-3B-Instruct-Q4_K_M.gguf atau"
echo "    Qwen3-1.7B-Q4_K_M.gguf) ke: ${REPO_ROOT}/models/model.gguf"
echo "    (atau ubah field 'path' di config/llm.local.gguf.json)"
echo " 2. Jalankan Simulacrum (tambahkan SIMULACRUM_AGENT_ROLE_PROFILE=tiny untuk model 0.6B-2B):"
echo "    cd ${REPO_ROOT}"
echo "    SIMULACRUM_AGENT_ROLE_PROFILE=tiny ./build-termux/apps/agent/simulacrum-agent config/llm.local.gguf.json"
echo "================================================================"
