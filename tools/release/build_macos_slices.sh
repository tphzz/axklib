#!/usr/bin/env bash

set -euo pipefail

usage() {
  cat <<'EOF'
Usage: build_macos_slices.sh --source-directory PATH --configuration NAME
       --sdk-path PATH --deployment-target VERSION --ref-type TYPE --ref-name NAME
       [--timing-log PATH]
EOF
}

source_directory=
configuration=
sdk_path=
deployment_target=
ref_type=
ref_name=
timing_log="${AXK_TIMING_LOG:-}"

while [[ $# -gt 0 ]]; do
  case "$1" in
    --source-directory)
      source_directory=$2
      shift 2
      ;;
    --configuration)
      configuration=$2
      shift 2
      ;;
    --sdk-path)
      sdk_path=$2
      shift 2
      ;;
    --deployment-target)
      deployment_target=$2
      shift 2
      ;;
    --ref-type)
      ref_type=$2
      shift 2
      ;;
    --ref-name)
      ref_name=$2
      shift 2
      ;;
    --timing-log)
      timing_log=$2
      shift 2
      ;;
    *)
      usage >&2
      exit 2
      ;;
  esac
done

for required in \
  source_directory configuration sdk_path deployment_target ref_type ref_name; do
  if [[ -z "${!required}" ]]; then
    echo "Missing required value: $required" >&2
    usage >&2
    exit 2
  fi
done

source_directory="$(cd "$source_directory" && pwd)"
configuration_lower="$(printf '%s' "$configuration" | tr '[:upper:]' '[:lower:]')"
sha="$(git -C "$source_directory" rev-parse --short=7 HEAD)"
build_jobs="${CMAKE_BUILD_PARALLEL_LEVEL:-$(sysctl -n hw.ncpu)}"

run_timed() {
  local phase=$1
  shift
  if [[ -n "$timing_log" ]]; then
    python3 "$source_directory/tools/python/ci_timings.py" run \
      --log "$timing_log" --phase "$phase" -- "$@"
  else
    "$@"
  fi
}

run_ctest_timed() {
  local phase=$1
  shift
  if [[ -n "$timing_log" ]]; then
    python3 "$source_directory/tools/python/ci_timings.py" ctest \
      --log "$timing_log" --phase "$phase" -- "$@"
  else
    "$@"
  fi
}

assert_clean_source() {
  local status

  status="$(git -C "$source_directory" status --porcelain --untracked-files=normal)"
  if [[ -n "$status" ]]; then
    printf 'CI source tree is modified:\n%s\n' "$status" >&2
    return 1
  fi
}

verify_thin_architecture() {
  local binary=$1
  local expected=$2
  local architectures

  architectures="$(lipo "$binary" -archs)"
  if [[ "$architectures" != "$expected" ]]; then
    echo "$binary contains '$architectures'; expected only '$expected'." >&2
    return 1
  fi
}

verify_deployment_target() {
  local binary=$1
  local build_information

  build_information="$(xcrun vtool -show-build "$binary")"
  if ! grep -Eq "minos[[:space:]]+$deployment_target([[:space:]]|$)" \
      <<< "$build_information"; then
    echo "$binary does not declare macOS $deployment_target as its minimum OS." >&2
    return 1
  fi
}

verify_runtime_closure() {
  local stage=$1
  local cli_dependencies
  local server_dependencies

  cli_dependencies="$(otool -L "$stage/bin/axklib")"
  server_dependencies="$(otool -L "$stage/bin/axklib-server")"
  printf '%s\n' "$cli_dependencies" "$server_dependencies"
  if grep -Eqi 'lib(axk|sndfile|soxr|FLAC|ogg|vorbis|opus|mpg123|mp3lame)' \
      <<< "$(tail -n +2 <<< "$cli_dependencies")"; then
    echo "CLI has a private native runtime dependency" >&2
    return 1
  fi
  if grep -Eqi 'lib(axk|sndfile|soxr|FLAC|ogg|vorbis|opus|mpg123|mp3lame)' \
      <<< "$(tail -n +2 <<< "$server_dependencies")"; then
    echo "server has a private native runtime dependency" >&2
    return 1
  fi
}

test_desktop_slice() {
  local platform=$1
  local architecture=$2
  local rust_target=$3
  local build_directory=$4
  local server=$5
  local cargo_root="${AXK_MACOS_CARGO_ROOT:-$source_directory/build/tmp/macos-cargo}"
  local cargo_target_directory="$cargo_root/$rust_target"
  local sidecar="$source_directory/apps/axkdeck/src-tauri/binaries/axklib-server-$rust_target"

  rm -rf "$cargo_target_directory"
  mkdir -p "$cargo_target_directory"

  if [[ "$architecture" == x86_64 ]]; then
    export CARGO_TARGET_X86_64_APPLE_DARWIN_RUNNER="/usr/bin/arch -x86_64"
  fi
  # Release Tauri bundling is performed once in macos-universal via
  # --target universal-apple-darwin; run slice cargo tests and sidecar checks here.
  AXKLIB_SERVER_BINARY="$server" \
  AXKLIB_BUILD_DIRECTORY="$build_directory" \
  AXKLIB_VERSION_METADATA_FILE="$build_directory/version_metadata.json" \
  AXKLIB_PACKAGE_BASENAME_FILE="$build_directory/package_basename.txt" \
  CARGO_TARGET_DIR="$cargo_target_directory" \
    run_timed "$platform cargo-test" \
      cargo +1.85 test --locked \
        --manifest-path "$source_directory/apps/axkdeck/src-tauri/Cargo.toml" \
        --target "$rust_target"
  verify_thin_architecture "$sidecar" "$architecture"
  if find "$cargo_target_directory" -type f -name CMakeCache.txt -print -quit | grep .; then
    echo "Cargo unexpectedly configured a nested axklib build." >&2
    return 1
  fi
}

package_slice() {
  local platform=$1
  local build_directory=$2
  local stage=$3
  local output="$source_directory/build/macos-slices/$platform"

  rm -rf "$output"
  mkdir -p "$output"
  run_timed "$platform package-slice" \
    tar -czf "$output/$platform.tar.gz" -C "$stage" .
  cp "$build_directory/version_metadata.json" \
    "$output/$platform-version-metadata.json"
  cp "$build_directory/package_basename.txt" \
    "$output/$platform-package-basename.txt"
}

build_slice() {
  local architecture=$1
  local triplet=$2
  local platform=$3
  local rust_target=$4
  local build_directory="$source_directory/build/native/$platform/$configuration_lower"
  local stage="$source_directory/build/tmp/macos-slice-$platform"
  local server="$stage/bin/axklib-server"
  local configure_arguments=()

  if [[ "$architecture" == "x86_64" ]]; then
    configure_arguments+=("-DCMAKE_CROSSCOMPILING_EMULATOR=/usr/bin/arch;-x86_64")
  fi
  if [[ -n "${SCCACHE_EXE:-}" ]]; then
    configure_arguments+=(
      "-DCMAKE_C_COMPILER_LAUNCHER=$SCCACHE_EXE"
      "-DCMAKE_CXX_COMPILER_LAUNCHER=$SCCACHE_EXE"
    )
  fi

  rm -rf "$build_directory" "$stage"
  mkdir -p "$build_directory" "$stage"
  run_timed "$platform configure" \
    cmake \
      -S "$source_directory" \
      -B "$build_directory" \
      -G Ninja \
      -DCMAKE_BUILD_TYPE="$configuration" \
      -DCMAKE_TOOLCHAIN_FILE="$source_directory/external/vcpkg/scripts/buildsystems/vcpkg.cmake" \
      -DCMAKE_OSX_ARCHITECTURES="$architecture" \
      -DCMAKE_OSX_SYSROOT="$sdk_path" \
      -DCMAKE_OSX_DEPLOYMENT_TARGET="$deployment_target" \
      -DAXK_BUILD_SERVER=ON \
      -DAXK_BUILD_DEVICES=ON \
      -DAXK_BUILD_SHARED_SDK=OFF \
      -DBUILD_TESTING=ON \
      -DAXK_CLI_SBOM_FILE="$build_directory/axklib-cli.spdx.json" \
      -DAXK_SERVER_SBOM_FILE="$build_directory/axklib-server.spdx.json" \
      -DVCPKG_TARGET_TRIPLET="$triplet" \
      -DVCPKG_OVERLAY_TRIPLETS="$source_directory/library/cmake/triplets" \
      ${configure_arguments[@]+"${configure_arguments[@]}"}
  run_timed "$platform build" \
    cmake --build "$build_directory" --parallel "$build_jobs"

  python3 "$source_directory/tools/python/release_metadata.py" resolve \
    --version-metadata-file "$build_directory/version_metadata.json" \
    --package-basename-file "$build_directory/package_basename.txt" \
    --ref-type "$ref_type" --ref-name "$ref_name" \
    --platform "$platform" --configuration "$configuration"
  python3 "$source_directory/tools/python/release_metadata.py" verify-cli \
    --version-metadata-file "$build_directory/version_metadata.json" \
    --package-basename-file "$build_directory/package_basename.txt" \
    --cli "$build_directory/apps/cli/axklib" \
    --git-sha-short "$sha" --ref-name "$ref_name"

  run_timed "$platform sbom (cli)" \
    uv --project "$source_directory/tools/python" run python \
      "$source_directory/tools/python/generate_sbom.py" --axklib-root "$source_directory" \
      --version-metadata-file "$build_directory/version_metadata.json" \
      --package-basename-file "$build_directory/package_basename.txt" \
      --profile cli --output "$build_directory/axklib-cli.spdx.json"
  run_timed "$platform sbom (server)" \
    uv --project "$source_directory/tools/python" run python \
      "$source_directory/tools/python/generate_sbom.py" --axklib-root "$source_directory" \
      --version-metadata-file "$build_directory/version_metadata.json" \
      --package-basename-file "$build_directory/package_basename.txt" \
      --profile server --output "$build_directory/axklib-server.spdx.json"

  # Native CTest can launch Intel test binaries through macOS translation.
  # Running an ARM64 Homebrew CTest itself under Rosetta fails before discovery.
  run_ctest_timed "$platform ctest" \
    ctest --test-dir "$build_directory" --parallel "$build_jobs" --output-on-failure --label-exclude server-smoke

  for component in cli server; do
    cmake --install "$build_directory" --prefix "$stage" --component "$component"
  done
  python3 "$source_directory/tools/python/inspect_package.py" "$stage"
  for binary in "$stage/bin/axklib" "$server"; do
    verify_thin_architecture "$binary" "$architecture"
    verify_deployment_target "$binary"
  done
  verify_runtime_closure "$stage"

  run_timed "$platform device-smoke" \
    python3 "$source_directory/tools/python/device_capability_smoke.py" \
      --server "$server" --architecture "$architecture" \
      --output-directory "$build_directory/device-capability-smoke"

  test_desktop_slice "$platform" "$architecture" "$rust_target" "$build_directory" "$server"
  package_slice "$platform" "$build_directory" "$stage"
}

assert_clean_source
build_slice x86_64 x64-osx-axk macos-x64 x86_64-apple-darwin
build_slice arm64 arm64-osx-axk macos-arm64 aarch64-apple-darwin
assert_clean_source
