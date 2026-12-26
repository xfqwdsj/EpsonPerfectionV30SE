#!/bin/sh
# Build the platform-independent scanner core through CMake and combine its static
# archives into one library that the Xcode app target can link as a single artifact.
set -eu

CONFIGURATION="${1:-Debug}"
ACTION="${2:-build}"

CMAKE_BIN=""
if command -v cmake >/dev/null 2>&1; then
  CMAKE_BIN=$(command -v cmake)
else
  for candidate in \
    /opt/homebrew/bin/cmake \
    /usr/local/bin/cmake \
    /Applications/CMake.app/Contents/bin/cmake
  do
    if [ -x "$candidate" ]; then
      CMAKE_BIN="$candidate"
      break
    fi
  done
fi
if [ -z "$CMAKE_BIN" ]; then
  echo "error: cmake not found in PATH, /opt/homebrew/bin, /usr/local/bin, or /Applications/CMake.app/Contents/bin" >&2
  exit 1
fi
case "$CONFIGURATION" in
  Debug) CONFIGURATION_LOWER="debug" ;;
  Release) CONFIGURATION_LOWER="release" ;;
  *)
    echo "error: unsupported Xcode configuration '$CONFIGURATION' (expected Debug or Release)" >&2
    exit 1
    ;;
esac

SCRIPT_DIR=$(CDPATH= cd -- "$(dirname "$0")" && pwd)
PROJECT_DIR=$(CDPATH= cd -- "$SCRIPT_DIR/.." && pwd)
REPOSITORY_ROOT=$(CDPATH= cd -- "$PROJECT_DIR/../.." && pwd)
BUILD_DIR="$PROJECT_DIR/.build/core-$CONFIGURATION_LOWER"
PRESET="macos-app-$CONFIGURATION_LOWER"

if [ "$ACTION" = "clean" ]; then
  if [ -f "$BUILD_DIR/CMakeCache.txt" ]; then
    "$CMAKE_BIN" --build "$BUILD_DIR" --target clean --parallel "${V30SCAN_JOBS:-4}"
  fi
  rm -f "$BUILD_DIR/libv30scan_core_bundle.a"
  exit 0
fi

cd "$REPOSITORY_ROOT"
"$CMAKE_BIN" --preset "$PRESET"

CACHE_FILE="$BUILD_DIR/CMakeCache.txt"
if [ ! -f "$CACHE_FILE" ]; then
  echo "error: CMake cache not found at $CACHE_FILE" >&2
  exit 1
fi
SCANNER_ENABLE_MOCK=$(sed -n 's/^SCANNER_ENABLE_MOCK:BOOL=//p' "$CACHE_FILE" | head -n 1)
BUILD_TARGETS="scanner_core scanner_transport_libusb scanner_transport_registry"
if [ "$SCANNER_ENABLE_MOCK" = "ON" ]; then
  BUILD_TARGETS="$BUILD_TARGETS scanner_transport_mock"
fi
"$CMAKE_BIN" --build "$BUILD_DIR" --target $BUILD_TARGETS --parallel "${V30SCAN_JOBS:-4}"

VCPKG_INSTALLED_DIR=$(sed -n 's/^VCPKG_INSTALLED_DIR:PATH=//p' "$CACHE_FILE" | head -n 1)
VCPKG_TRIPLET=$(sed -n 's/^VCPKG_TARGET_TRIPLET:STRING=//p' "$CACHE_FILE" | head -n 1)
if [ -z "$VCPKG_INSTALLED_DIR" ] || [ -z "$VCPKG_TRIPLET" ]; then
  echo "error: could not determine vcpkg installation directory from $CACHE_FILE" >&2
  exit 1
fi

VCPKG_LIB_DIR="$VCPKG_INSTALLED_DIR/$VCPKG_TRIPLET/lib"
SCANNER_CORE_LIB="$BUILD_DIR/scanner_core/libscanner_core.a"
SCANNER_IMAGE_LIB="$BUILD_DIR/scanner_core/image/libscanner_image.a"
SCANNER_IMAGE_GPU_LIB="$BUILD_DIR/scanner_core/image/libscanner_image_gpu.a"
SCANNER_LIBUSB_LIB="$BUILD_DIR/scanner_transport/libusb/libscanner_transport_libusb.a"
SCANNER_REGISTRY_LIB="$BUILD_DIR/scanner_transport/registry/libscanner_transport_registry.a"
SCANNER_MOCK_LIB="$BUILD_DIR/scanner_transport/mock/libscanner_transport_mock.a"
LCMS_LIB="$VCPKG_LIB_DIR/liblcms2.a"
PNG_LIB="$VCPKG_LIB_DIR/libpng16.a"
ZLIB_LIB="$VCPKG_LIB_DIR/libz.a"
LIBUSB_LIB="$VCPKG_LIB_DIR/libusb-1.0.a"
OUTPUT_LIB="$BUILD_DIR/libv30scan_core_bundle.a"

for artifact in "$SCANNER_CORE_LIB" "$SCANNER_IMAGE_LIB" "$SCANNER_IMAGE_GPU_LIB" "$SCANNER_LIBUSB_LIB" "$SCANNER_REGISTRY_LIB" "$LCMS_LIB" "$PNG_LIB" "$ZLIB_LIB" "$LIBUSB_LIB"; do
  if [ ! -f "$artifact" ]; then
    echo "error: expected CMake/vcpkg artifact not found: $artifact" >&2
    exit 1
  fi
done
if [ "$SCANNER_ENABLE_MOCK" = "ON" ] && [ ! -f "$SCANNER_MOCK_LIB" ]; then
  echo "error: expected CMake mock artifact not found: $SCANNER_MOCK_LIB" >&2
  exit 1
fi

rm -f "$OUTPUT_LIB"
if [ "$SCANNER_ENABLE_MOCK" = "ON" ]; then
  /usr/bin/libtool -static -o "$OUTPUT_LIB" \
    "$SCANNER_CORE_LIB" "$SCANNER_IMAGE_LIB" "$SCANNER_IMAGE_GPU_LIB" "$SCANNER_LIBUSB_LIB" \
    "$SCANNER_REGISTRY_LIB" "$SCANNER_MOCK_LIB" "$LCMS_LIB" "$PNG_LIB" "$ZLIB_LIB" "$LIBUSB_LIB"
else
  /usr/bin/libtool -static -o "$OUTPUT_LIB" \
    "$SCANNER_CORE_LIB" "$SCANNER_IMAGE_LIB" "$SCANNER_IMAGE_GPU_LIB" "$SCANNER_LIBUSB_LIB" \
    "$SCANNER_REGISTRY_LIB" "$LCMS_LIB" "$PNG_LIB" "$ZLIB_LIB" "$LIBUSB_LIB"
fi
echo "Built $OUTPUT_LIB"
