#ifndef SCANNER_SCANNER_C_API_H
#define SCANNER_SCANNER_C_API_H

/*
 * Public C ABI header. C consumers require C23 or later; C++ consumers require C++23 or later.
 */

#ifdef __cplusplus
#include <cstddef>
#include <cstdint>
using std::int32_t;
using std::int64_t;
using std::size_t;
using std::uint16_t;
using std::uint32_t;
using std::uint64_t;
using std::uint8_t;
#else
#include <stddef.h>
#include <stdint.h>
#endif

#include "scanner/scanner_diagnostics.h"
#include "scanner/scanner_gpu_support.h"
#include "scanner/scanner_transport_support.h"

static constexpr uint32_t SCANNER_DEVICE_NAME_CAPACITY = 64U;
static constexpr uint32_t SCANNER_FIRMWARE_SHA256_CAPACITY = 65U;
static constexpr uint32_t SCANNER_PAPER_ID_CAPACITY = 32U;
static constexpr uint32_t SCANNER_PAPER_NAME_CAPACITY = 32U;

#ifdef __cplusplus
extern "C" {
// NOLINTBEGIN(modernize-use-trailing-return-type) -- exported C ABI declarations must stay valid C.
#endif

#ifdef _WIN32
#ifdef SCANNER_CORE_SHARED
#ifdef SCANNER_CORE_BUILD
#define SCANNER_C_API __declspec(dllexport)
#else
#define SCANNER_C_API __declspec(dllimport)
#endif
#else
#define SCANNER_C_API
#endif
#else
#ifdef SCANNER_CORE_SHARED
#define SCANNER_C_API __attribute__((visibility("default")))
#else
#define SCANNER_C_API
#endif
#endif

/*
 * Every function below that can fail returns scanner_result by value. Callers must treat the
 * result as move-only: keep one live copy and call scanner_result_free on the final copy when
 * done; disposal is a no-op for payload-less results. status controls flow and diagnostic.id
 * identifies the specific fact. If diagnostic.payload_kind is PATH, diagnostic.path.data points
 * into owned_text and remains valid until scanner_result_free. Errors never cross the C ABI as
 * C++ exceptions. If copying optional payload text fails, status and diagnostic.id are preserved
 * and an empty payload is returned.
 *
 * Status and diagnostic enums are defined in scanner/scanner_diagnostics.h.
 */

typedef struct scanner_handle scanner_handle;

// NOLINTNEXTLINE(cppcoreguidelines-use-enum-class) -- fixed-width C ABI enum remains unscoped.
typedef enum scanner_color_mode : uint32_t {
  SCANNER_COLOR_RGB = 0,
  SCANNER_COLOR_GRAYSCALE = 1,
  SCANNER_COLOR_BINARY = 2, /* Monochrome capture; final binary output uses scanner_output_color_mode. */
} scanner_color_mode;

// NOLINTNEXTLINE(cppcoreguidelines-use-enum-class) -- fixed-width C ABI enum remains unscoped.
typedef enum scanner_pixel_format : uint32_t {
  SCANNER_PIXEL_FORMAT_GRAY8 = 0,
  SCANNER_PIXEL_FORMAT_GRAY16 = 1,
  SCANNER_PIXEL_FORMAT_RGB8 = 2,
  SCANNER_PIXEL_FORMAT_RGB16 = 3,
  SCANNER_PIXEL_FORMAT_BINARY1 = 4,
} scanner_pixel_format;

// Stable fixed-width IDs: auto=0, cpu=1, metal=2, vulkan=3. Backend-specific IDs are declared
// only for backends supported by the target platform; omitted IDs remain reserved. Platform
// support is declared by scanner_gpu_support.h and is independent from build inclusion and
// runtime availability.
// NOLINTNEXTLINE(cppcoreguidelines-use-enum-class) -- fixed-width C ABI enum remains unscoped.
typedef enum scanner_processing_backend : uint32_t {
  SCANNER_PROCESSING_BACKEND_AUTO = 0,
  SCANNER_PROCESSING_BACKEND_CPU = 1,
#if SCANNER_GPU_SUPPORTS_METAL
  SCANNER_PROCESSING_BACKEND_METAL = 2,
#endif
#if SCANNER_GPU_SUPPORTS_VULKAN
  SCANNER_PROCESSING_BACKEND_VULKAN = 3,
#endif
} scanner_processing_backend;

// NOLINTNEXTLINE(cppcoreguidelines-use-enum-class) -- fixed-width C ABI enum remains unscoped.
typedef enum scanner_transport_backend : uint32_t {
  SCANNER_TRANSPORT_BACKEND_MOCK = 0,
#if SCANNER_TRANSPORT_SUPPORTS_LIBUSB
  SCANNER_TRANSPORT_BACKEND_LIBUSB = 1,
#endif
#if SCANNER_TRANSPORT_SUPPORTS_USBSCAN
  SCANNER_TRANSPORT_BACKEND_USBSCAN = 2,
#endif
} scanner_transport_backend;

// NOLINTNEXTLINE(cppcoreguidelines-use-enum-class) -- fixed-width C ABI enum remains unscoped.
typedef enum scanner_scan_flag : uint32_t {
  SCANNER_SCAN_FLAG_NONE = 0,
} scanner_scan_flag;

typedef struct scanner_scan_options {
  scanner_color_mode color_mode;
  uint32_t bit_depth; /* 8 or 16 capture sample depth; binary capture returns gray8 raw monochrome samples */
  uint32_t x_dpi;
  uint32_t y_dpi;
  uint32_t left;
  uint32_t top;
  uint32_t width;
  uint32_t height;
  uint32_t block_lines; /* 1..255 native scan line-block hint */
  uint32_t flags;       /* Reserved; must be SCANNER_SCAN_FLAG_NONE (0). */
} scanner_scan_options;

typedef struct scanner_image_view {
  uint32_t width;
  uint32_t height;
  uint32_t bit_depth;       /* 8, 16, or 1 for binary output */
  uint32_t channels;        /* 1 or 3 */
  uint32_t row_stride;      /* Bytes per row; binary uses ceil(width / 8). */
  uint32_t pixel_format[2]; /* {scanner_pixel_format value, reserved zero} */
  const uint8_t* pixels;    /* Borrowed pointer to the caller's output buffer. */
  size_t pixels_size;       /* Total image bytes written to pixels. */
} scanner_image_view;

typedef struct scanner_device_info {
  uint16_t vendor_id;
  uint16_t product_id;
  uint16_t model_id;
  char name[SCANNER_DEVICE_NAME_CAPACITY];                /* NUL-terminated UTF-8, truncated if necessary. */
  char firmware_sha256[SCANNER_FIRMWARE_SHA256_CAPACITY]; /* NUL-terminated 64-character lowercase hex
                                                             SHA-256. */
} scanner_device_info;

typedef struct scanner_shading_map_info {
  uint32_t width;      /* Columns in the lookup. */
  uint32_t channels;   /* Must match the image channels passed to post-processing. */
  size_t sample_count; /* Number of doubles required in each output array. */
} scanner_shading_map_info;

typedef struct scanner_scan_progress {
  uint64_t bytes_received;
  uint32_t rows_received;
  uint32_t total_rows;
  double fraction;
} scanner_scan_progress;

// NOLINTNEXTLINE(cppcoreguidelines-use-enum-class) -- fixed-width C ABI enum remains unscoped.
typedef enum scanner_output_color_mode : uint32_t {
  SCANNER_OUTPUT_COLOR_PRESERVE = 0,
  SCANNER_OUTPUT_COLOR_RGB = 1,
  SCANNER_OUTPUT_COLOR_GRAYSCALE = 2,
  SCANNER_OUTPUT_COLOR_BINARY = 3,
} scanner_output_color_mode;

// NOLINTNEXTLINE(cppcoreguidelines-use-enum-class) -- fixed-width C ABI enum remains unscoped.
typedef enum scanner_scale_mode : uint32_t {
  SCANNER_SCALE_NONE = 0,
  SCANNER_SCALE_FIT = 1,
  SCANNER_SCALE_FILL = 2,
  SCANNER_SCALE_STRETCH = 3,
} scanner_scale_mode;

// NOLINTNEXTLINE(cppcoreguidelines-use-enum-class) -- fixed-width C ABI enum remains unscoped.
typedef enum scanner_output_target : uint32_t {
  SCANNER_OUTPUT_TARGET_SOURCE = 0,
  SCANNER_OUTPUT_TARGET_PAPER = 1,
  SCANNER_OUTPUT_TARGET_CUSTOM_PIXELS = 2,
} scanner_output_target;

typedef struct scanner_channel_tone {
  double shadow_input;
  double highlight_input;
  double shadow_output;
  double highlight_output;
  double gamma;
} scanner_channel_tone;

/** @brief Controls for paper background normalization. */
typedef struct scanner_background_normalization_options {
  uint32_t enabled;       /* Non-zero enables background normalization. */
  double strength;        /* Blend strength in [0, 1]. */
  double scale;           /* Tile-scale multiplier in [0.5, 2]. */
  double smoothing;       /* Full-field edge-preserving smoothing in [0, 1]. */
  double ink_protection;  /* Faint foreground protection in [0, 1]. */
  double color_tolerance; /* Colored-paper acceptance in [0, 1]. */
} scanner_background_normalization_options;

typedef struct scanner_postprocess_options {
  uint32_t calibration_enabled;
  double calibration_strength;
  const double* shading_dark;
  const double* shading_gain;
  uint32_t shading_width;
  uint32_t shading_channels;
  uint32_t crop_enabled;
  double crop_left;
  double crop_top;
  double crop_width;
  double crop_height;
  uint32_t output_width; /* 0 with output_height 0 keeps cropped dimensions. */
  uint32_t output_height;
  uint32_t scale_mode;        /* scanner_scale_mode */
  uint32_t output_color_mode; /* scanner_output_color_mode */
  uint32_t ordered_dither;
  double gamma;
  scanner_channel_tone tone_r;
  scanner_channel_tone tone_g;
  scanner_channel_tone tone_b;
  double brightness;
  double contrast;
  double saturation;
  double color_balance_r;
  double color_balance_g;
  double color_balance_b;
  double descreen;
  double dust_removal;
  double backlight_correction;
  double grain_reduction;
  double color_restoration;
  double auto_exposure;
  double ade;
  double unsharp_amount;
  double unsharp_radius;
  const uint8_t* icc_profile;
  size_t icc_profile_size;
  int32_t icc_rendering_intent;
  scanner_background_normalization_options background_normalization;
} scanner_postprocess_options;

/**
 * @brief Immutable built-in paper definition returned in a static array.
 * @details String fields are NUL-terminated UTF-8 and the caller does not own the storage.
 */
typedef struct scanner_paper_defaults {
  char id[SCANNER_PAPER_ID_CAPACITY];     /* Stable paper identifier, NUL-terminated. */
  char name[SCANNER_PAPER_NAME_CAPACITY]; /* Display name, NUL-terminated UTF-8. */
  double width_inches;                    /* Paper width in inches, derived from millimetres. */
  double height_inches;                   /* Paper height in inches, derived from millimetres. */
} scanner_paper_defaults;

/**
 * @brief Immutable product defaults shared by C++ and platform clients.
 * @details The embedded post-processing snapshot retains NULL borrowed pointers for shading and
 * ICC data because the defaults contain no caller-owned buffers.
 */
typedef struct scanner_defaults {
  scanner_scan_options scan;                     /* Canonical scan configuration. */
  scanner_postprocess_options postprocess;       /* Canonical post-processing configuration. */
  scanner_paper_defaults scan_paper;             /* Scan-area paper default. */
  scanner_paper_defaults target_paper;           /* Post-process output paper default. */
  scanner_output_target output_target;           /* Output canvas policy. */
  uint32_t custom_output_width;                  /* Custom output width in pixels; default zero. */
  uint32_t custom_output_height;                 /* Custom output height in pixels; default zero. */
  scanner_processing_backend processing_backend; /* Default image-processing backend. */
  scanner_transport_backend
    transport_backend;       /* Preferred platform transport backend; mock is never an implicit fallback. */
  uint32_t remember_history; /* Non-zero retains scan history. */
} scanner_defaults;

/* Called synchronously on the scan thread. `progress` is valid only during the callback. */
typedef void (*scanner_progress_callback)(const scanner_scan_progress* progress, void* user_data);
/* Called synchronously on the scan thread; return non-zero to request cancellation. */
typedef int (*scanner_cancel_callback)(void* user_data);

/**
 * @brief Creates a device handle with an independent configuration.
 * @details backend_kind must be a scanner_transport_backend value supported on the target
 * platform; stable IDs remain mock=0, libusb=1, and usbscan=2 where supported. Unsupported or
 * unknown numeric values return SCANNER_STATUS_INVALID_ARGUMENT with an ALLOWED_VALUES payload
 * containing the target platform's exact legal ID set. A supported backend that is not
 * registered in this process returns SCANNER_STATUS_NOT_SUPPORTED. The selected backend must be
 * installed in the core registry before this call; use the registry layer's try-install/status
 * contract when authorization or build availability needs to be queried. firmware_path is optional, must be
 * NUL-terminated UTF-8 when non-NULL, and is copied during this call; the caller may release it
 * immediately afterward. On any returned failure, *out_handle is set to NULL (when out_handle is
 * non-NULL). The returned handle is owned by the caller and must be released exactly once with
 * scanner_handle_destroy.
 * @param backend_kind Backend selector; see scanner_transport_backend.
 * @param firmware_path Optional user-owned firmware path; NULL/empty means none.
 * @param allow_reference_hardware Non-zero enables the experimental 04B8:0131 reference profile.
 * @param out_handle Output pointer receiving the created handle; must not be NULL.
 * @return Value-returned result; release with scanner_result_free().
 */
SCANNER_C_API scanner_result scanner_handle_create(int backend_kind,
                                                   const char* firmware_path,
                                                   int allow_reference_hardware,
                                                   scanner_handle** out_handle);

/**
 * @brief Opens and initializes the device, including the firmware policy and capability query.
 * @details `handle` must be valid. Calling open on an already-open handle returns
 * SCANNER_STATUS_INVALID_ARGUMENT. Not thread-safe with any other call on the same handle.
 * @param handle Handle created by scanner_handle_create.
 * @return Value-returned result; release with scanner_result_free().
 */
SCANNER_C_API scanner_result scanner_handle_open(scanner_handle* handle);

/**
 * @brief Closes the device while retaining the handle for status/error inspection or reopening.
 * @details Idempotent; calling close on an already-closed handle returns SCANNER_STATUS_OK.
 * Must not run concurrently with scan/open/cancel on the same handle.
 * @param handle Handle created by scanner_handle_create.
 * @return Value-returned result; release with scanner_result_free().
 */
SCANNER_C_API scanner_result scanner_handle_close(scanner_handle* handle);

/**
 * @brief Copies device capabilities into a caller-owned structure.
 * @details May be called before or after open. The output structure is zeroed and filled by
 * the library; embedded strings are fixed-size arrays owned by the caller. No allocation is
 * returned and no pointer needs to be freed.
 * @param handle Handle created by scanner_handle_create.
 * @param out_info Required caller-owned output structure; must not be NULL.
 * @return Value-returned result; release with scanner_result_free().
 */
SCANNER_C_API scanner_result scanner_handle_get_info(const scanner_handle* handle,
                                                     scanner_device_info* out_info);

/**
 * @brief Scans into a caller-provided pixel buffer using a size-query protocol.
 * @details Required pointer arguments (handle, options, out_image, out_required_size) must be
 * non-NULL. The core zeroes *out_image on entry. Call first with pixels == NULL and
 * pixels_capacity == 0: this is a size query, returns SCANNER_STATUS_OK, writes the required byte
 * count to *out_required_size, leaves *out_image zeroed, and does not require an open device.
 * Allocate at least that many bytes, then call again with pixels pointing to the caller-owned
 * buffer and pixels_capacity set to its byte capacity. Passing pixels == NULL with non-zero
 * capacity, or capacity smaller than the required size, returns SCANNER_STATUS_BUFFER_TOO_SMALL,
 * writes the required size to *out_required_size, and leaves *out_image zeroed and the buffer
 * untouched. On SCANNER_STATUS_OK the scan is complete, *out_image describes the pixels written to
 * `pixels`, and *out_required_size equals out_image->pixels_size. The library never stores the
 * pixels pointer beyond the call and never writes more than `pixels_capacity` bytes. No bytes
 * are written to the pixel buffer unless the scan succeeds.
 *
 * progress_cb and cancel_cb are optional (NULL allowed). Their user_data values are passed
 * back unchanged and must remain valid for the duration of the call. Callbacks execute
 * synchronously on the scan thread; they must not retain callback argument pointers, re-enter
 * non-cancel APIs, or destroy the handle. Return non-zero from cancel_cb to request a
 * cooperative cancel, which causes SCANNER_STATUS_CANCELLED. scanner_handle_cancel may be
 * called from another thread during a scan, but the handle must stay alive until the scan
 * returns. All other calls on the same handle must be externally serialized.
 * @param handle Handle created by scanner_handle_create.
 * @param options Required validated scan geometry and color options.
 * @param out_image Required caller-owned image-view output.
 * @param pixels Caller-owned output buffer, or NULL for a size query.
 * @param pixels_capacity Capacity of pixels in bytes; must be 0 when pixels is NULL.
 * @param out_required_size Output pointer receiving the required byte count.
 * @param progress_cb Optional progress callback.
 * @param progress_user_data Opaque context passed to progress_cb.
 * @param cancel_cb Optional cancellation poll callback.
 * @param cancel_user_data Opaque context passed to cancel_cb.
 * @return Value-returned result; release with scanner_result_free().
 */
SCANNER_C_API scanner_result scanner_handle_scan(scanner_handle* handle,
                                                 const scanner_scan_options* options,
                                                 scanner_image_view* out_image,
                                                 uint8_t* pixels,
                                                 size_t pixels_capacity,
                                                 size_t* out_required_size,
                                                 scanner_progress_callback progress_cb,
                                                 void* progress_user_data,
                                                 scanner_cancel_callback cancel_cb,
                                                 void* cancel_user_data);

/**
 * @brief Copies the shading lookup derived from the most recent scan calibration.
 * @details Call after a successful scanner_handle_scan and before closing/destroying the handle.
 * Capture always leaves decoded pixels uncalibrated and retains this lookup for the single
 * post-process calibration pass. Call first with dark == NULL and
 * gain == NULL and capacity_samples == 0 to query out_info and *out_required_samples. A copy
 * call requires both dark and gain non-NULL and capacity_samples >= sample_count; the library
 * copies exactly sample_count doubles into each caller-owned array and never retains either
 * pointer. If no calibration map is available, returns SCANNER_STATUS_NOT_SUPPORTED and leaves
 * the output arrays untouched. This call must be externally serialized with scan/open/close.
 * @param handle Handle created by scanner_handle_create.
 * @param out_info Output width, channels, and sample count; must not be NULL.
 * @param dark Optional caller-owned destination for sample_count dark values.
 * @param gain Optional caller-owned destination for sample_count gain values.
 * @param capacity_samples Number of doubles available in each destination array.
 * @param out_required_samples Output pointer receiving the required sample count; must not be NULL.
 * @return Value-returned result; release with scanner_result_free().
 */
SCANNER_C_API scanner_result scanner_handle_get_shading_map(const scanner_handle* handle,
                                                            scanner_shading_map_info* out_info,
                                                            double* dark,
                                                            double* gain,
                                                            size_t capacity_samples,
                                                            size_t* out_required_samples);

/**
 * @brief Requests cooperative cancellation of an in-flight scan.
 * @details This is the only function safe to call concurrently with scanner_handle_scan on the
 * same valid handle. It is non-blocking and does not destroy the handle; the scan call must
 * still return before the handle can be closed or destroyed. Cancellation is cooperative and
 * bounded by the configured I/O timeout.
 * @param handle Handle created by scanner_handle_create.
 * @return Value-returned result; release with scanner_result_free().
 */
SCANNER_C_API scanner_result scanner_handle_cancel(scanner_handle* handle);

/**
 * @brief Returns the immutable product configuration defaults.
 * @details The returned pointer has static lifetime and must not be modified or freed. Scan and
 * post-processing values align with the macOS application defaults; generic post-processing
 * callers that need output-mode preservation should use scanner_postprocess_options_default().
 * @return Non-NULL process-lifetime defaults snapshot; safe to read concurrently.
 */
SCANNER_C_API const scanner_defaults* scanner_defaults_get();

/**
 * @brief Returns the immutable built-in paper definitions.
 * @details The returned array has static lifetime and must not be modified or freed. When
 * out_count is non-NULL, it receives the number of returned entries.
 * @param out_count Optional count output.
 * @return Non-NULL process-lifetime array of built-in paper definitions; safe to read
 * concurrently when `out_count` is not shared between callers.
 */
SCANNER_C_API const scanner_paper_defaults* scanner_builtin_papers_get(size_t* out_count);

/**
 * @brief Fills post-processing options with identity defaults.
 * @details out_options must be non-NULL. The function zeroes the structure and sets the shared
 * product defaults: full crop enabled, scale_mode=SCANNER_SCALE_FILL, gamma=1, unsharp_radius=1,
 * calibration_enabled=1, calibration_strength=1, background normalization defaults, and identity
 * tone curves. output_color_mode remains SCANNER_OUTPUT_COLOR_PRESERVE at this generic image API
 * boundary, and output dimensions remain 0x0. Callers must still supply shading pointers when
 * calibration should use a captured lookup and set all desired controls explicitly.
 * @param out_options Caller-owned destination structure; must not be NULL.
 * @return Value-returned result; release with scanner_result_free().
 */
SCANNER_C_API scanner_result scanner_postprocess_options_default(scanner_postprocess_options* out_options);

/**
 * @brief Applies non-destructive crop, calibration, color, tone, filter, and resize processing.
 * @details Pure image operation; no scanner handle is required and calls are thread-safe.
 * `input` describes a caller-owned borrowed pixel buffer and is never retained. `pixels == NULL`
 * with `pixels_capacity == 0` performs a size query: fills the output shape in `out_image`,
 * writes the required byte count to `*out_required_size`, and leaves pixels NULL. A copy call
 * requires `pixels_capacity >= required`; on success `out_image` describes the bytes written to
 * the caller-owned output buffer and `out_image->pixels == pixels`. On any error `out_image` is
 * zeroed, `pixels` is not written, and `*out_required_size` is still updated when it can be
 * computed. If `options->calibration_enabled` is non-zero and shading pointers are non-NULL,
 * both arrays must contain `shading_width * shading_channels` doubles. If output_width and
 * output_height are both zero, geometry only crops. Optional ICC bytes are borrowed for the
 * duration of the call.
 * @param input Borrowed input image description; must not be NULL.
 * @param options Post-processing options; must not be NULL.
 * @param out_image Caller-owned output image description; must not be NULL.
 * @param pixels Caller-owned output buffer, or NULL for a size query.
 * @param pixels_capacity Capacity of pixels in bytes; must be 0 when pixels is NULL.
 * @param out_required_size Output pointer receiving the required byte count; must not be NULL.
 * @return Value-returned result; release with scanner_result_free().
 */
SCANNER_C_API scanner_result scanner_image_process(const scanner_image_view* input,
                                                   const scanner_postprocess_options* options,
                                                   scanner_image_view* out_image,
                                                   uint8_t* pixels,
                                                   size_t pixels_capacity,
                                                   size_t* out_required_size);

/**
 * @brief Queries whether an image-processing backend can execute on this host.
 * @details Thread-safe and independent of any scanner handle. `SCANNER_PROCESSING_BACKEND_AUTO`
 * reports whether an accelerated backend is compiled and available for automatic selection;
 * `SCANNER_PROCESSING_BACKEND_CPU` is always available; each accelerated backend declared for the
 * target platform reports runtime usability and may initialize its process-wide device cache.
 * A backend supported by the target platform but omitted from this build, or lacking a suitable
 * hardware device, reports 0. A backend ID unsupported by the target platform is an invalid
 * argument rather than a runtime-unavailable backend. Software Vulkan adapters do not count as
 * available. The function retains no caller memory.
 * @param backend Backend selection to query; must be a supported scanner_processing_backend value.
 * @param out_available Required caller-owned output receiving 1 when available or 0 otherwise.
 * @return Value-returned result; release with scanner_result_free(). Returns
 * SCANNER_STATUS_INVALID_ARGUMENT for NULL output or an unknown backend.
 */
SCANNER_C_API scanner_result scanner_image_processing_backend_available(scanner_processing_backend backend,
                                                                        int* out_available);

/**
 * @brief Applies post-processing with explicit backend selection and reports the backend used.
 * @details Same input, option, size-query, and caller-owned pixel-buffer contract as
 * scanner_image_process(). A size query computes the output shape and required bytes without
 * executing the selected backend. `requested_backend` selects CPU, an accelerated backend
 * declared for the target platform, or automatic selection. SCANNER_PROCESSING_BACKEND_AUTO uses
 * an available accelerated backend when the requested pipeline is supported and otherwise falls
 * back to CPU without failing. An explicit accelerated backend returns a structured error when
 * that backend is unsupported, not compiled, unavailable, or cannot run the input; Vulkan
 * failures retain stage-specific diagnostics and the native VkResult in the platform payload.
 * Validation and execution errors are not hidden by automatic fallback.
 * `out_used_backend` is optional (NULL allowed) and is caller-owned. It is set to
 * SCANNER_PROCESSING_BACKEND_AUTO on entry and on error or a size query; on a successful copy
 * call it receives the backend that produced out_image. The function never retains input,
 * option, shading, ICC, or output pointers beyond the call and writes bytes to `pixels` only on
 * success. Only out_used_backend and out_required_size may be updated on failure; invalid required
 * pointers cannot be zeroed.
 * @param input Borrowed input image description; must not be NULL.
 * @param options Post-processing options; must not be NULL.
 * @param out_image Caller-owned output image description; must not be NULL.
 * @param pixels Caller-owned output buffer, or NULL for a size query.
 * @param pixels_capacity Capacity of pixels in bytes; must be 0 when pixels is NULL.
 * @param out_required_size Output pointer receiving the required byte count; must not be NULL.
 * @param requested_backend Backend selection; must be a valid scanner_processing_backend value.
 * @param out_used_backend Optional caller-owned output receiving the backend used on success.
 * @return Value-returned result; release with scanner_result_free().
 */
SCANNER_C_API scanner_result scanner_image_process_with_backend(const scanner_image_view* input,
                                                                const scanner_postprocess_options* options,
                                                                scanner_image_view* out_image,
                                                                uint8_t* pixels,
                                                                size_t pixels_capacity,
                                                                size_t* out_required_size,
                                                                scanner_processing_backend requested_backend,
                                                                scanner_processing_backend* out_used_backend);

/**
 * @brief Destroys a handle and releases all internally owned resources.
 * @details Passing NULL is a no-op. The pointer must not be used afterward, and this function
 * must not run concurrently with any other call on the same handle. Call once per successful
 * scanner_handle_create.
 * @param handle Handle to destroy, or NULL.
 */
SCANNER_C_API void scanner_handle_destroy(
  scanner_handle* handle); // NOLINT(misc-const-correctness) -- delete requires a non-const pointee.

/**
 * @brief Allocates a caller-owned byte buffer for use as scan output.
 * @details Utility allocator paired with scanner_buffer_free. out_buffer must be non-NULL.
 * For size 0, returns SCANNER_STATUS_OK and sets *out_buffer to NULL. For size > 0, returns a
 * non-NULL allocation or SCANNER_STATUS_OUT_OF_MEMORY and sets *out_buffer to NULL on failure.
 * The allocation is independent of any scanner handle.
 * @param size Byte count to allocate.
 * @param out_buffer Output pointer receiving the allocated buffer address.
 * @return Value-returned result; release with scanner_result_free().
 */
SCANNER_C_API scanner_result scanner_buffer_alloc(size_t size, uint8_t** out_buffer);

/**
 * @brief Frees a buffer returned by scanner_buffer_alloc.
 * @details NULL is a no-op. The pointer must come from scanner_buffer_alloc and be freed
 * exactly once; do not use free, delete, or any other deallocator.
 * @param buffer Buffer returned by scanner_buffer_alloc, or NULL.
 */
SCANNER_C_API void scanner_buffer_free(uint8_t* buffer);

#ifdef __cplusplus
// NOLINTEND(modernize-use-trailing-return-type)
}
#endif

#endif /* SCANNER_SCANNER_C_API_H */
