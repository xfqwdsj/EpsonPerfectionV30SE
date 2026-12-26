import Foundation

struct ScannerShadingMap: Equatable {
  let width: UInt32
  let channels: UInt32
  let dark: [Double]
  let gain: [Double]
}

private func toneOptions(_ tone: ChannelToneSettings) -> scanner_channel_tone {
  scanner_channel_tone(
    shadow_input: tone.shadowInput,
    highlight_input: tone.highlightInput,
    shadow_output: tone.shadowOutput,
    highlight_output: tone.highlightOutput,
    gamma: tone.gamma
  )
}

private func outputColorModeValue(_ mode: ScanColorMode) -> UInt32 {
  switch mode {
  case .rgb: SCANNER_OUTPUT_COLOR_RGB.rawValue
  case .grayscale: SCANNER_OUTPUT_COLOR_GRAYSCALE.rawValue
  case .binary: SCANNER_OUTPUT_COLOR_BINARY.rawValue
  }
}

private func scaleModeValue(_ mode: ScaleMode) -> UInt32 {
  switch mode {
  case .fill: SCANNER_SCALE_FILL.rawValue
  case .fit: SCANNER_SCALE_FIT.rawValue
  case .stretch: SCANNER_SCALE_STRETCH.rawValue
  }
}

private func withPostprocessOptions<T>(
  capture: ScanCapture,
  recipe: EditRecipe,
  _ body: (inout scanner_postprocess_options) throws -> T
) throws -> T {
  var options = scanner_postprocess_options()
  var defaultResult = scanner_postprocess_options_default(&options)
  let defaultOutcome = takeScannerResult(&defaultResult)
  guard defaultOutcome.status == .ok else {
    throw ScannerCoreError.postProcessCoreFailed(defaultOutcome.diagnostic)
  }
  options.calibration_enabled = recipe.calibrationEnabled ? 1 : 0
  options.calibration_strength = recipe.calibrationStrength
  options.background_normalization.enabled = recipe.backgroundNormalizationEnabled ? 1 : 0
  options.background_normalization.strength = recipe.backgroundNormalizationStrength
  options.background_normalization.scale = recipe.backgroundNormalizationScale
  options.background_normalization.smoothing = recipe.backgroundNormalizationSmoothing
  options.background_normalization.ink_protection = recipe.backgroundNormalizationInkProtection
  options.background_normalization.color_tolerance = recipe.backgroundNormalizationColorTolerance
  options.crop_left = recipe.crop.left
  options.crop_top = recipe.crop.top
  options.crop_width = recipe.crop.width
  options.crop_height = recipe.crop.height
  if let size = recipe.outputPixelSize(for: capture.configuration) {
    options.output_width = UInt32(max(1, size.width))
    options.output_height = UInt32(max(1, size.height))
    options.scale_mode = scaleModeValue(recipe.scaleMode)
  } else {
    options.output_width = 0
    options.output_height = 0
    options.scale_mode = SCANNER_SCALE_NONE.rawValue
  }
  options.output_color_mode = outputColorModeValue(capture.configuration.colorMode)
  options.ordered_dither = recipe.orderedDither ? 1 : 0
  options.gamma = recipe.gamma
  options.tone_r = toneOptions(recipe.toneR)
  options.tone_g = toneOptions(recipe.toneG)
  options.tone_b = toneOptions(recipe.toneB)
  options.brightness = recipe.brightness
  options.contrast = recipe.contrast
  options.saturation = recipe.saturation
  options.color_balance_r = recipe.colorBalance.red
  options.color_balance_g = recipe.colorBalance.green
  options.color_balance_b = recipe.colorBalance.blue
  options.descreen = recipe.filters.descreen
  options.dust_removal = recipe.filters.dustRemoval
  options.backlight_correction = recipe.auto.backlightCorrection
  options.grain_reduction = recipe.filters.grainReduction
  options.color_restoration = recipe.auto.colorRestoration
  options.auto_exposure = recipe.auto.autoExposure
  options.ade = recipe.auto.ade
  options.unsharp_amount = recipe.unsharpAmount
  options.unsharp_radius = recipe.unsharpRadius
  if let shading = capture.shading {
    return try shading.dark.withUnsafeBufferPointer { darkBuffer in
      try shading.gain.withUnsafeBufferPointer { gainBuffer in
        guard let darkBase = darkBuffer.baseAddress, let gainBase = gainBuffer.baseAddress else {
          throw ScannerCoreError.postProcessFailed(.shadingLookupEmpty)
        }
        options.shading_dark = darkBase
        options.shading_gain = gainBase
        options.shading_width = shading.width
        options.shading_channels = shading.channels
        return try body(&options)
      }
    }
  }
  return try body(&options)
}

func renderCapturedImage(
  capture: ScanCapture,
  recipe: EditRecipe,
  backend: ImageProcessingBackend
) throws -> ScannerProcessedImage {
  try capture.rawPixels.withUnsafeBytes { rawBuffer in
    guard let rawBase = rawBuffer.bindMemory(to: UInt8.self).baseAddress else {
      throw ScannerCoreError.postProcessFailed(.rawCaptureEmpty)
    }
    var inputView = scanner_image_view()
    inputView.width = capture.width
    inputView.height = capture.height
    inputView.bit_depth = capture.bitDepth
    inputView.channels = capture.channels
    inputView.row_stride = capture.rowStride
    inputView.pixel_format = (capture.pixelFormat, 0)
    inputView.pixels = rawBase
    inputView.pixels_size = capture.rawPixels.count

    return try withPostprocessOptions(capture: capture, recipe: recipe) { options in
      var outputView = scanner_image_view()
      var requiredSize = 0
      var queryResult = scanner_image_process_with_backend(
        &inputView,
        &options,
        &outputView,
        nil,
        0,
        &requiredSize,
        backend.cValue,
        nil
      )
      let queryOutcome = takeScannerResult(&queryResult)
      guard queryOutcome.status == .ok, requiredSize > 0 else {
        throw ScannerCoreError.postProcessCoreFailed(queryOutcome.diagnostic)
      }

      var output = Data(count: requiredSize)
      var finalSize = requiredSize
      var usedBackend = SCANNER_PROCESSING_BACKEND_AUTO
      let processOutcome = output.withUnsafeMutableBytes { outputBuffer -> ScannerCallResult in
        guard let outputBase = outputBuffer.bindMemory(to: UInt8.self).baseAddress else {
          return ScannerCallResult(
            status: .invalidArgument,
            diagnostic: ScannerDiagnostic(id: .nullPointer, payload: .none)
          )
        }
        var result = scanner_image_process_with_backend(
          &inputView,
          &options,
          &outputView,
          outputBase,
          requiredSize,
          &finalSize,
          backend.cValue,
          &usedBackend
        )
        return takeScannerResult(&result)
      }
      guard processOutcome.status == .ok else {
        throw ScannerCoreError.postProcessCoreFailed(processOutcome.diagnostic)
      }
      guard finalSize == outputView.pixels_size else {
        throw ScannerCoreError.postProcessFailed(.outputSizeMismatch)
      }
      guard let resolvedBackend = ImageProcessingBackend.from(cValue: usedBackend) else {
        throw ScannerCoreError.postProcessFailed(.unrecognizedProcessingBackend)
      }
      return ScannerProcessedImage(
        buffer: try makeImageBuffer(view: outputView, pixels: output),
        backendUsed: resolvedBackend
      )
    }
  }
}
