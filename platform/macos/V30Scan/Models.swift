import AppKit
import Foundation
import ImageIO
import UniformTypeIdentifiers

enum SidebarSection: String, CaseIterable, Identifiable {
  case scan
  case presets
  case history
  case diagnostics

  var id: String { rawValue }

  var title: String {
    switch self {
    case .scan: String(localized: .commonScan)
    case .presets: String(localized: .sidebarPresets)
    case .history: String(localized: .sidebarHistory)
    case .diagnostics: String(localized: .sidebarDiagnostics)
    }
  }

  var systemImage: String {
    switch self {
    case .scan: "viewfinder"
    case .presets: "slider.horizontal.3"
    case .history: "clock.arrow.circlepath"
    case .diagnostics: "stethoscope"
    }
  }

  var supportsInspector: Bool {
    switch self {
    case .scan, .history:
      true
    case .presets, .diagnostics:
      false
    }
  }
}

enum ScanBackend: String, CaseIterable, Identifiable, Codable {
  case device
  case mock

  var id: String { rawValue }

  var title: String {
    switch self {
    case .device: String(localized: .backendUsb)
    case .mock: String(localized: .backendMockDemo)
    }
  }

  var backendKind: Int32 {
    switch self {
    case .device: 1
    case .mock: 0
    }
  }

  var cValue: scanner_transport_backend {
    switch self {
    case .device: SCANNER_TRANSPORT_BACKEND_LIBUSB
    case .mock: SCANNER_TRANSPORT_BACKEND_MOCK
    }
  }

  init?(cValue: scanner_transport_backend) {
    if cValue == SCANNER_TRANSPORT_BACKEND_LIBUSB {
      self = .device
    } else if cValue == SCANNER_TRANSPORT_BACKEND_MOCK {
      self = .mock
    } else {
      return nil
    }
  }

  var isMock: Bool { self == .mock }
}

struct ScannerTransportBackendStatus: Identifiable, Equatable, Sendable {
  let backend: ScanBackend
  let compiled: Bool
  let installed: Bool
  let available: Bool

  var id: ScanBackend { backend }
}

enum ScannerConnectionState: Equatable {
  case mock
  case searching
  case disconnected
  case connected(ScannerUSBDevice)
  case unavailable(String)

  var isConnected: Bool {
    if case .connected = self {
      return true
    }
    return false
  }
}

enum FirmwareValidationState: Equatable {
  case none
  case checking
  case valid(sha256: String)
  case mismatch(sha256: String)
  case unreadable(String)
}

enum ScanColorMode: String, CaseIterable, Identifiable, Codable {
  case rgb
  case grayscale
  case binary

  init?(cValue: scanner_color_mode) {
    if cValue == SCANNER_COLOR_RGB {
      self = .rgb
    } else if cValue == SCANNER_COLOR_GRAYSCALE {
      self = .grayscale
    } else if cValue == SCANNER_COLOR_BINARY {
      self = .binary
    } else {
      return nil
    }
  }

  init?(outputValue: UInt32) {
    switch outputValue {
    case UInt32(SCANNER_OUTPUT_COLOR_RGB.rawValue): self = .rgb
    case UInt32(SCANNER_OUTPUT_COLOR_GRAYSCALE.rawValue): self = .grayscale
    case UInt32(SCANNER_OUTPUT_COLOR_BINARY.rawValue): self = .binary
    default: return nil
    }
  }

  var id: String { rawValue }

  var title: String {
    switch self {
    case .rgb: String(localized: .scanColorRgb)
    case .grayscale: String(localized: .scanColorGrayscale)
    case .binary: String(localized: .scanColorBinary)
    }
  }

  var systemImage: String {
    switch self {
    case .rgb: "paintpalette"
    case .grayscale: "circle.lefthalf.filled"
    case .binary: "square.split.diagonal.2x2"
    }
  }
}

enum ScanBitDepth: Int, CaseIterable, Identifiable, Codable {
  case eight = 8
  case sixteen = 16

  var id: Int { rawValue }

  var title: String {
    rawValue == 8 ? String(localized: .scanDepth8) : String(localized: .scanDepth16)
  }
}

enum ImageProcessingBackend: String, CaseIterable, Identifiable, Codable {
  case automatic
  case cpu
  case metal

  var id: String { rawValue }

  var title: String {
    switch self {
    case .automatic: String(localized: .processingBackendAuto)
    case .cpu: String(localized: .processingBackendCpu)
    case .metal: String(localized: .processingBackendMetal)
    }
  }

  var cValue: scanner_processing_backend {
    switch self {
    case .automatic: SCANNER_PROCESSING_BACKEND_AUTO
    case .cpu: SCANNER_PROCESSING_BACKEND_CPU
    case .metal: SCANNER_PROCESSING_BACKEND_METAL
    }
  }

  static func from(cValue: scanner_processing_backend) -> ImageProcessingBackend? {
    if cValue == SCANNER_PROCESSING_BACKEND_CPU {
      return .cpu
    }
    if cValue == SCANNER_PROCESSING_BACKEND_METAL {
      return .metal
    }
    if cValue == SCANNER_PROCESSING_BACKEND_AUTO {
      return .automatic
    }
    return nil
  }
}

enum PaperSource: String, Codable, Comparable {
  case builtin
  case system
  case custom

  static func < (lhs: PaperSource, rhs: PaperSource) -> Bool {
    let order: [PaperSource] = [.system, .custom, .builtin]
    return (order.firstIndex(of: lhs) ?? 0) < (order.firstIndex(of: rhs) ?? 0)
  }
}

struct PaperSpec: Codable, Hashable, Identifiable {
  var id: String
  var name: String
  var widthInches: Double
  var heightInches: Double
  var source: PaperSource

  static let minDimensionInches = 0.25
  static let maxWidthInches = 8.5
  static let maxHeightInches = 11.7

  static var builtIns: [PaperSpec] { ScannerDefaults.builtInPapers }

  private static func builtIn(_ id: String) -> PaperSpec {
    guard let paper = builtIns.first(where: { $0.id == id }) else {
      preconditionFailure("missing built-in paper \(id)")
    }
    return paper
  }

  static var a4: PaperSpec { builtIn("builtin.a4") }
  static var usLetter: PaperSpec { builtIn("builtin.letter") }
  static var photo4x6: PaperSpec { builtIn("builtin.photo4x6") }

  var displayTitle: String {
    guard source == .builtin else { return name }
    switch id {
    case Self.a4.id: return String(localized: .scanPaperA4)
    case Self.usLetter.id: return String(localized: .scanPaperLetter)
    case Self.photo4x6.id: return String(localized: .scanPaperPhoto4X6)
    default: return name
    }
  }

  var widthMillimeters: Double { widthInches * 25.4 }
  var heightMillimeters: Double { heightInches * 25.4 }
  var aspectRatio: Double { widthInches / max(heightInches, 0.0001) }

  var dimensionText: String {
    let widthInchesText = widthInches.formatted(.number.precision(.fractionLength(2)))
    let heightInchesText = heightInches.formatted(.number.precision(.fractionLength(2)))
    let widthMillimetersText = widthMillimeters.formatted(.number.precision(.fractionLength(0)))
    let heightMillimetersText = heightMillimeters.formatted(.number.precision(.fractionLength(0)))
    return String(
      localized: .paperDimensionText(
        widthInchesText, heightInchesText, widthMillimetersText, heightMillimetersText))
  }

  var validationMessage: String? {
    guard widthInches.isFinite, heightInches.isFinite else {
      return String(localized: .paperValidationFinite)
    }
    guard widthInches >= Self.minDimensionInches, heightInches >= Self.minDimensionInches else {
      return String(localized: .paperValidationMinimum)
    }
    guard widthInches <= Self.maxWidthInches, heightInches <= Self.maxHeightInches else {
      return String(localized: .paperValidationBounds)
    }
    return nil
  }
}

enum ScannerDefaults {
  struct Scan {
    let colorMode: ScanColorMode
    let bitDepth: ScanBitDepth
    let dpi: Int
    let blockLines: UInt32
    let paper: PaperSpec
  }

  struct Recipe {
    let calibrationEnabled: Bool
    let calibrationStrength: Double
    let backgroundNormalizationEnabled: Bool
    let backgroundNormalizationStrength: Double
    let backgroundNormalizationScale: Double
    let backgroundNormalizationSmoothing: Double
    let backgroundNormalizationInkProtection: Double
    let backgroundNormalizationColorTolerance: Double
    let crop: NormalizedCropRect
    let outputTarget: OutputTarget
    let scaleMode: ScaleMode
    let targetPaper: PaperSpec
    let customWidth: Int
    let customHeight: Int
    let gamma: Double
    let unsharpAmount: Double
    let unsharpRadius: Double
    let brightness: Double
    let contrast: Double
    let saturation: Double
    let colorBalance: ColorBalanceSettings
    let tones: [ChannelToneSettings]
    let auto: AutoEnhancementSettings
    let filters: FilterEnhancementSettings
    let orderedDither: Bool
  }

  static let builtInPapers: [PaperSpec] = loadBuiltInPapers()
  static let scan: Scan = loadScan()
  static let recipe: Recipe = loadRecipe()
  static let backend: ScanBackend = loadBackend()
  static let processingBackend: ImageProcessingBackend = loadProcessingBackend()
  static let rememberHistory: Bool = snapshot().remember_history != 0

  private static func snapshot() -> scanner_defaults {
    guard let pointer = scanner_defaults_get() else {
      preconditionFailure("scanner_defaults_get returned null")
    }
    return pointer.pointee
  }

  private static func makePaper(_ raw: scanner_paper_defaults) -> PaperSpec {
    PaperSpec(
      id: decodeCString(raw.id),
      name: decodeCString(raw.name),
      widthInches: raw.width_inches,
      heightInches: raw.height_inches,
      source: .builtin
    )
  }

  private static func loadBuiltInPapers() -> [PaperSpec] {
    var count = 0
    guard let pointer = scanner_builtin_papers_get(&count) else {
      preconditionFailure("scanner_builtin_papers_get returned null")
    }
    return UnsafeBufferPointer(start: pointer, count: count).map(makePaper)
  }

  private static func loadScan() -> Scan {
    let raw = snapshot()
    guard
      let colorMode = ScanColorMode(cValue: raw.scan.color_mode),
      let bitDepth = ScanBitDepth(rawValue: Int(raw.scan.bit_depth))
    else {
      preconditionFailure("invalid scanner scan defaults")
    }
    return Scan(
      colorMode: colorMode,
      bitDepth: bitDepth,
      dpi: Int(raw.scan.x_dpi),
      blockLines: raw.scan.block_lines,
      paper: makePaper(raw.scan_paper)
    )
  }

  private static func loadRecipe() -> Recipe {
    let raw = snapshot()
    let postprocess = raw.postprocess
    guard
      let outputTarget = OutputTarget(cValue: raw.output_target),
      let scaleMode = ScaleMode(cValue: postprocess.scale_mode)
    else {
      preconditionFailure("invalid scanner post-process defaults")
    }
    let backgrounds = postprocess.background_normalization
    let tones = [
      ChannelToneSettings(
        shadowInput: postprocess.tone_r.shadow_input,
        highlightInput: postprocess.tone_r.highlight_input,
        shadowOutput: postprocess.tone_r.shadow_output,
        highlightOutput: postprocess.tone_r.highlight_output,
        gamma: postprocess.tone_r.gamma
      ),
      ChannelToneSettings(
        shadowInput: postprocess.tone_g.shadow_input,
        highlightInput: postprocess.tone_g.highlight_input,
        shadowOutput: postprocess.tone_g.shadow_output,
        highlightOutput: postprocess.tone_g.highlight_output,
        gamma: postprocess.tone_g.gamma
      ),
      ChannelToneSettings(
        shadowInput: postprocess.tone_b.shadow_input,
        highlightInput: postprocess.tone_b.highlight_input,
        shadowOutput: postprocess.tone_b.shadow_output,
        highlightOutput: postprocess.tone_b.highlight_output,
        gamma: postprocess.tone_b.gamma
      ),
    ]
    return Recipe(
      calibrationEnabled: postprocess.calibration_enabled != 0,
      calibrationStrength: postprocess.calibration_strength,
      backgroundNormalizationEnabled: backgrounds.enabled != 0,
      backgroundNormalizationStrength: backgrounds.strength,
      backgroundNormalizationScale: backgrounds.scale,
      backgroundNormalizationSmoothing: backgrounds.smoothing,
      backgroundNormalizationInkProtection: backgrounds.ink_protection,
      backgroundNormalizationColorTolerance: backgrounds.color_tolerance,
      crop: NormalizedCropRect(
        left: postprocess.crop_left,
        top: postprocess.crop_top,
        width: postprocess.crop_width,
        height: postprocess.crop_height
      ),
      outputTarget: outputTarget,
      scaleMode: scaleMode,
      targetPaper: makePaper(raw.target_paper),
      customWidth: Int(raw.custom_output_width),
      customHeight: Int(raw.custom_output_height),
      gamma: postprocess.gamma,
      unsharpAmount: postprocess.unsharp_amount,
      unsharpRadius: postprocess.unsharp_radius,
      brightness: postprocess.brightness,
      contrast: postprocess.contrast,
      saturation: postprocess.saturation,
      colorBalance: ColorBalanceSettings(
        red: postprocess.color_balance_r,
        green: postprocess.color_balance_g,
        blue: postprocess.color_balance_b
      ),
      tones: tones,
      auto: AutoEnhancementSettings(
        autoExposure: postprocess.auto_exposure,
        backlightCorrection: postprocess.backlight_correction,
        colorRestoration: postprocess.color_restoration,
        ade: postprocess.ade
      ),
      filters: FilterEnhancementSettings(
        descreen: postprocess.descreen,
        grainReduction: postprocess.grain_reduction,
        dustRemoval: postprocess.dust_removal
      ),
      orderedDither: postprocess.ordered_dither != 0
    )
  }

  private static func loadBackend() -> ScanBackend {
    guard let backend = ScanBackend(cValue: snapshot().transport_backend) else {
      preconditionFailure("invalid scanner transport backend default")
    }
    return backend
  }

  private static func loadProcessingBackend() -> ImageProcessingBackend {
    guard let backend = ImageProcessingBackend.from(cValue: snapshot().processing_backend) else {
      preconditionFailure("invalid scanner processing backend default")
    }
    return backend
  }
}

struct ScanConfiguration: Codable, Equatable {
  var colorMode: ScanColorMode = ScannerDefaults.scan.colorMode
  var bitDepth: ScanBitDepth = ScannerDefaults.scan.bitDepth
  var dpi: Int = ScannerDefaults.scan.dpi
  var paper: PaperSpec = ScannerDefaults.scan.paper
  var blockLines: UInt32 = ScannerDefaults.scan.blockLines

  /// Mock scans use a bounded sample area so a high-DPI preset remains responsive.
  static let demoPreviewMaxEdge = 1400
  /// Real scans reject processed output buffers above 256 MiB to keep memory predictable.
  static let maxRealOutputBytes = 256 * 1024 * 1024
  /// Raw RGB machine output stored for non-destructive editing is capped separately.
  static let maxRawCaptureBytes = 512 * 1024 * 1024
  private static let maxWidthBaseUnits = 40800
  private static let maxHeightBaseUnits = 56160
  private static let opticalDpi = 4800

  var naturalPixelWidth: Int {
    max(1, Int((paper.widthInches * Double(dpi)).rounded()))
  }

  var naturalPixelHeight: Int {
    max(1, Int((paper.heightInches * Double(dpi)).rounded()))
  }

  private func previewScale(for backend: ScanBackend) -> Double {
    guard backend == .mock else { return 1.0 }
    let longest = Double(max(naturalPixelWidth, naturalPixelHeight))
    return min(1.0, Double(Self.demoPreviewMaxEdge) / longest)
  }

  func pixelWidth(for backend: ScanBackend) -> Int {
    max(1, Int((Double(naturalPixelWidth) * previewScale(for: backend)).rounded()))
  }

  func pixelHeight(for backend: ScanBackend) -> Int {
    max(1, Int((Double(naturalPixelHeight) * previewScale(for: backend)).rounded()))
  }

  func usesReducedSample(for backend: ScanBackend) -> Bool {
    previewScale(for: backend) < 0.999
  }

  func estimatedRawCaptureBytes(for backend: ScanBackend) -> Int {
    let width = pixelWidth(for: backend)
    let height = pixelHeight(for: backend)
    let bytesPerSample = bitDepth == .sixteen ? 2 : 1
    return width * height * 3 * bytesPerSample
  }

  func estimatedOutputBytes(for backend: ScanBackend) -> Int {
    let width = pixelWidth(for: backend)
    let height = pixelHeight(for: backend)
    let rowBytes: Int
    switch colorMode {
    case .binary:
      rowBytes = (width + 7) / 8
    case .rgb:
      rowBytes = width * 3 * (bitDepth == .sixteen ? 2 : 1)
    case .grayscale:
      rowBytes = width * (bitDepth == .sixteen ? 2 : 1)
    }
    return rowBytes * height
  }

  func formattedOutputBytes(for backend: ScanBackend) -> String {
    let bytes = Double(estimatedOutputBytes(for: backend))
    if bytes >= 1_073_741_824.0 {
      return String(format: "%.2f GB", bytes / 1_073_741_824.0)
    }
    return String(format: "%.1f MB", bytes / 1_048_576.0)
  }

  func formattedRawCaptureBytes(for backend: ScanBackend) -> String {
    let bytes = Double(estimatedRawCaptureBytes(for: backend))
    if bytes >= 1_073_741_824.0 {
      return String(format: "%.2f GB", bytes / 1_073_741_824.0)
    }
    return String(format: "%.1f MB", bytes / 1_048_576.0)
  }

  func dimensionSummary(for backend: ScanBackend) -> String {
    let width = pixelWidth(for: backend)
    let height = pixelHeight(for: backend)
    guard backend == .device else {
      return String(localized: .scanDimension(Int32(width), Int32(height)))
    }
    return String(
      localized: .scanDimensionWithBytes(
        Int32(width), Int32(height), formattedOutputBytes(for: backend)))
  }

  func rawCaptureDimensionsSummary(for backend: ScanBackend) -> String {
    String(
      localized: .scanDimension(Int32(pixelWidth(for: backend)), Int32(pixelHeight(for: backend))))
  }

  func realValidationMessage() -> String? {
    if let paperError = paper.validationMessage {
      return paperError
    }
    let width = naturalPixelWidth
    let height = naturalPixelHeight
    if width > 65535 || height > 65535 {
      return String(localized: .validationCoordinateRange)
    }
    let maxWidth = Self.maxWidthBaseUnits * dpi / Self.opticalDpi
    let maxHeight = Self.maxHeightBaseUnits * dpi / Self.opticalDpi
    if width > maxWidth || height > maxHeight {
      return String(localized: .validationBedBounds)
    }
    if estimatedOutputBytes(for: .device) > Self.maxRealOutputBytes {
      return String(localized: .validationBufferLimit)
    }
    if estimatedRawCaptureBytes(for: .device) > Self.maxRawCaptureBytes {
      return String(localized: .validationRawBufferLimit)
    }
    return nil
  }

  var summary: String {
    String(
      localized: .scanConfigSummary(Int32(dpi), colorMode.title, bitDepth.title, paper.displayTitle)
    )
  }
}

struct NormalizedCropRect: Codable, Equatable, Sendable {
  var left: Double
  var top: Double
  var width: Double
  var height: Double

  static var full: NormalizedCropRect { ScannerDefaults.recipe.crop }

  var isValid: Bool {
    left.isFinite && top.isFinite && width.isFinite && height.isFinite && left >= 0.0 && top >= 0.0
      && width > 0.0 && height > 0.0 && left + width <= 1.0 + 1e-9 && top + height <= 1.0 + 1e-9
  }

  func clamped() -> NormalizedCropRect {
    var rect = self
    rect.width = min(max(rect.width, 0.01), 1.0)
    rect.height = min(max(rect.height, 0.01), 1.0)
    rect.left = min(max(rect.left, 0.0), 1.0 - rect.width)
    rect.top = min(max(rect.top, 0.0), 1.0 - rect.height)
    return rect
  }

  static func centered(aspectRatio: Double, inset: Double = 0.08) -> NormalizedCropRect {
    let usable = max(0.1, 1.0 - 2.0 * inset)
    let sourceAspect = max(aspectRatio, 0.0001)
    var width = usable
    var height = usable
    if sourceAspect >= 1.0 {
      height = min(usable, usable / sourceAspect)
    } else {
      width = min(usable, usable * sourceAspect)
    }
    return NormalizedCropRect(
      left: (1.0 - width) / 2.0,
      top: (1.0 - height) / 2.0,
      width: width,
      height: height
    )
  }
}

enum ScaleMode: String, CaseIterable, Codable, Identifiable {
  case fill
  case fit
  case stretch

  init?(cValue: UInt32) {
    switch cValue {
    case UInt32(SCANNER_SCALE_FILL.rawValue): self = .fill
    case UInt32(SCANNER_SCALE_FIT.rawValue): self = .fit
    case UInt32(SCANNER_SCALE_STRETCH.rawValue): self = .stretch
    default: return nil
    }
  }

  var id: String { rawValue }

  var title: String {
    switch self {
    case .fill: String(localized: .postprocessScaleFill)
    case .fit: String(localized: .postprocessScaleFit)
    case .stretch: String(localized: .postprocessScaleStretch)
    }
  }

  var explanation: String {
    switch self {
    case .fill: String(localized: .postprocessScaleFillHelp)
    case .fit: String(localized: .postprocessScaleFitHelp)
    case .stretch: String(localized: .postprocessScaleStretchHelp)
    }
  }
}

enum OutputTarget: String, CaseIterable, Codable, Identifiable {
  case source
  case paper
  case customPixels

  init?(cValue: scanner_output_target) {
    if cValue == SCANNER_OUTPUT_TARGET_SOURCE {
      self = .source
    } else if cValue == SCANNER_OUTPUT_TARGET_PAPER {
      self = .paper
    } else if cValue == SCANNER_OUTPUT_TARGET_CUSTOM_PIXELS {
      self = .customPixels
    } else {
      return nil
    }
  }

  var id: String { rawValue }

  var title: String {
    switch self {
    case .source: String(localized: .postprocessOutputSource)
    case .paper: String(localized: .postprocessOutputPaper)
    case .customPixels: String(localized: .postprocessOutputCustom)
    }
  }
}

struct ChannelToneSettings: Codable, Equatable, Sendable {
  var shadowInput: Double
  var highlightInput: Double
  var shadowOutput: Double
  var highlightOutput: Double
  var gamma: Double

  static var identity: ChannelToneSettings { ScannerDefaults.recipe.tones[0] }

  var isIdentity: Bool {
    let identity = Self.identity
    return shadowInput == identity.shadowInput && highlightInput == identity.highlightInput
      && shadowOutput == identity.shadowOutput && highlightOutput == identity.highlightOutput
      && gamma == identity.gamma
  }
}

struct ColorBalanceSettings: Codable, Equatable, Sendable {
  var red: Double
  var green: Double
  var blue: Double

  static var neutral: ColorBalanceSettings { ScannerDefaults.recipe.colorBalance }
}

struct AutoEnhancementSettings: Codable, Equatable, Sendable {
  var autoExposure: Double
  var backlightCorrection: Double
  var colorRestoration: Double
  var ade: Double

  static var neutral: AutoEnhancementSettings { ScannerDefaults.recipe.auto }
}

struct FilterEnhancementSettings: Codable, Equatable, Sendable {
  var descreen: Double
  var grainReduction: Double
  var dustRemoval: Double

  static var neutral: FilterEnhancementSettings { ScannerDefaults.recipe.filters }
}

struct EditRecipe: Codable, Equatable, Sendable {
  var calibrationEnabled: Bool = ScannerDefaults.recipe.calibrationEnabled
  var calibrationStrength: Double = ScannerDefaults.recipe.calibrationStrength
  var backgroundNormalizationEnabled: Bool = ScannerDefaults.recipe.backgroundNormalizationEnabled
  var backgroundNormalizationStrength: Double =
    ScannerDefaults.recipe.backgroundNormalizationStrength
  var backgroundNormalizationScale: Double =
    ScannerDefaults.recipe.backgroundNormalizationScale
  var backgroundNormalizationSmoothing: Double =
    ScannerDefaults.recipe.backgroundNormalizationSmoothing
  var backgroundNormalizationInkProtection: Double =
    ScannerDefaults.recipe.backgroundNormalizationInkProtection
  var backgroundNormalizationColorTolerance: Double =
    ScannerDefaults.recipe.backgroundNormalizationColorTolerance
  var crop: NormalizedCropRect = ScannerDefaults.recipe.crop
  var outputTarget: OutputTarget = ScannerDefaults.recipe.outputTarget
  var scaleMode: ScaleMode = ScannerDefaults.recipe.scaleMode
  var targetPaper: PaperSpec = ScannerDefaults.recipe.targetPaper
  var customWidth: Int = ScannerDefaults.recipe.customWidth
  var customHeight: Int = ScannerDefaults.recipe.customHeight
  var gamma: Double = ScannerDefaults.recipe.gamma
  var unsharpAmount: Double = ScannerDefaults.recipe.unsharpAmount
  var unsharpRadius: Double = ScannerDefaults.recipe.unsharpRadius
  var brightness: Double = ScannerDefaults.recipe.brightness
  var contrast: Double = ScannerDefaults.recipe.contrast
  var saturation: Double = ScannerDefaults.recipe.saturation
  var colorBalance: ColorBalanceSettings = ScannerDefaults.recipe.colorBalance
  var tones: [ChannelToneSettings] = ScannerDefaults.recipe.tones
  var auto: AutoEnhancementSettings = ScannerDefaults.recipe.auto
  var filters: FilterEnhancementSettings = ScannerDefaults.recipe.filters
  var orderedDither: Bool = ScannerDefaults.recipe.orderedDither

  static let neutral = EditRecipe()

  init() {}

  private enum CodingKeys: String, CodingKey {
    case calibrationEnabled
    case calibrationStrength
    case backgroundNormalizationEnabled
    case backgroundNormalizationStrength
    case backgroundNormalizationScale
    case backgroundNormalizationSmoothing
    case backgroundNormalizationInkProtection
    case backgroundNormalizationColorTolerance
    case crop
    case outputTarget
    case scaleMode
    case targetPaper
    case customWidth
    case customHeight
    case gamma
    case unsharpAmount
    case unsharpRadius
    case brightness
    case contrast
    case saturation
    case colorBalance
    case tones
    case auto
    case filters
    case orderedDither
  }

  init(from decoder: Decoder) throws {
    let container = try decoder.container(keyedBy: CodingKeys.self)
    let defaults = ScannerDefaults.recipe
    calibrationEnabled =
      try container.decodeIfPresent(Bool.self, forKey: .calibrationEnabled)
      ?? defaults.calibrationEnabled
    calibrationStrength =
      try container.decodeIfPresent(Double.self, forKey: .calibrationStrength)
      ?? defaults.calibrationStrength
    backgroundNormalizationEnabled =
      try container.decodeIfPresent(Bool.self, forKey: .backgroundNormalizationEnabled)
      ?? defaults.backgroundNormalizationEnabled
    backgroundNormalizationStrength =
      try container.decodeIfPresent(Double.self, forKey: .backgroundNormalizationStrength)
      ?? defaults.backgroundNormalizationStrength
    backgroundNormalizationScale =
      try container.decodeIfPresent(Double.self, forKey: .backgroundNormalizationScale)
      ?? defaults.backgroundNormalizationScale
    backgroundNormalizationSmoothing =
      try container.decodeIfPresent(Double.self, forKey: .backgroundNormalizationSmoothing)
      ?? defaults.backgroundNormalizationSmoothing
    backgroundNormalizationInkProtection =
      try container.decodeIfPresent(Double.self, forKey: .backgroundNormalizationInkProtection)
      ?? defaults.backgroundNormalizationInkProtection
    backgroundNormalizationColorTolerance =
      try container.decodeIfPresent(Double.self, forKey: .backgroundNormalizationColorTolerance)
      ?? defaults.backgroundNormalizationColorTolerance
    crop = try container.decodeIfPresent(NormalizedCropRect.self, forKey: .crop) ?? defaults.crop
    outputTarget =
      try container.decodeIfPresent(OutputTarget.self, forKey: .outputTarget)
      ?? defaults.outputTarget
    scaleMode =
      try container.decodeIfPresent(ScaleMode.self, forKey: .scaleMode) ?? defaults.scaleMode
    targetPaper =
      try container.decodeIfPresent(PaperSpec.self, forKey: .targetPaper) ?? defaults.targetPaper
    customWidth =
      try container.decodeIfPresent(Int.self, forKey: .customWidth) ?? defaults.customWidth
    customHeight =
      try container.decodeIfPresent(Int.self, forKey: .customHeight) ?? defaults.customHeight
    gamma = try container.decodeIfPresent(Double.self, forKey: .gamma) ?? defaults.gamma
    unsharpAmount =
      try container.decodeIfPresent(Double.self, forKey: .unsharpAmount) ?? defaults.unsharpAmount
    unsharpRadius =
      try container.decodeIfPresent(Double.self, forKey: .unsharpRadius) ?? defaults.unsharpRadius
    brightness =
      try container.decodeIfPresent(Double.self, forKey: .brightness) ?? defaults.brightness
    contrast = try container.decodeIfPresent(Double.self, forKey: .contrast) ?? defaults.contrast
    saturation =
      try container.decodeIfPresent(Double.self, forKey: .saturation) ?? defaults.saturation
    colorBalance =
      try container.decodeIfPresent(ColorBalanceSettings.self, forKey: .colorBalance)
      ?? defaults.colorBalance
    var decodedTones =
      try container.decodeIfPresent([ChannelToneSettings].self, forKey: .tones) ?? defaults.tones
    while decodedTones.count < defaults.tones.count {
      decodedTones.append(defaults.tones[decodedTones.count])
    }
    if decodedTones.count > defaults.tones.count {
      decodedTones.removeLast(decodedTones.count - defaults.tones.count)
    }
    tones = decodedTones
    auto =
      try container.decodeIfPresent(AutoEnhancementSettings.self, forKey: .auto) ?? defaults.auto
    filters =
      try container.decodeIfPresent(FilterEnhancementSettings.self, forKey: .filters)
      ?? defaults.filters
    orderedDither =
      try container.decodeIfPresent(Bool.self, forKey: .orderedDither) ?? defaults.orderedDither
  }

  var toneR: ChannelToneSettings {
    get { tones.indices.contains(0) ? tones[0] : .identity }
    set {
      ensureTones()
      tones[0] = newValue
    }
  }
  var toneG: ChannelToneSettings {
    get { tones.indices.contains(1) ? tones[1] : .identity }
    set {
      ensureTones()
      tones[1] = newValue
    }
  }
  var toneB: ChannelToneSettings {
    get { tones.indices.contains(2) ? tones[2] : .identity }
    set {
      ensureTones()
      tones[2] = newValue
    }
  }

  mutating func resetOutput() {
    let defaults = ScannerDefaults.recipe
    outputTarget = defaults.outputTarget
    targetPaper = defaults.targetPaper
    scaleMode = defaults.scaleMode
    customWidth = defaults.customWidth
    customHeight = defaults.customHeight
  }

  mutating func resetCrop() {
    crop = ScannerDefaults.recipe.crop
  }

  mutating func resetCalibration() {
    let defaults = ScannerDefaults.recipe
    calibrationEnabled = defaults.calibrationEnabled
    calibrationStrength = defaults.calibrationStrength
  }

  mutating func resetBackgroundNormalization() {
    let defaults = ScannerDefaults.recipe
    backgroundNormalizationEnabled = defaults.backgroundNormalizationEnabled
    backgroundNormalizationStrength = defaults.backgroundNormalizationStrength
    backgroundNormalizationScale = defaults.backgroundNormalizationScale
    backgroundNormalizationSmoothing = defaults.backgroundNormalizationSmoothing
    backgroundNormalizationInkProtection = defaults.backgroundNormalizationInkProtection
    backgroundNormalizationColorTolerance = defaults.backgroundNormalizationColorTolerance
  }

  mutating func resetAuto() {
    auto = ScannerDefaults.recipe.auto
  }

  mutating func resetToneAndColor() {
    let defaults = ScannerDefaults.recipe
    gamma = defaults.gamma
    brightness = defaults.brightness
    contrast = defaults.contrast
    saturation = defaults.saturation
  }

  mutating func resetColorBalance() {
    colorBalance = ScannerDefaults.recipe.colorBalance
  }

  mutating func resetLevels() {
    tones = ScannerDefaults.recipe.tones
  }

  mutating func resetFilters() {
    let defaults = ScannerDefaults.recipe
    filters = defaults.filters
    unsharpAmount = defaults.unsharpAmount
    unsharpRadius = defaults.unsharpRadius
    orderedDither = defaults.orderedDither
  }

  private mutating func ensureTones() {
    while tones.count < 3 {
      tones.append(.identity)
    }
    if tones.count > 3 {
      tones.removeLast(tones.count - 3)
    }
  }

  func outputPixelSize(for configuration: ScanConfiguration) -> (width: Int, height: Int)? {
    switch outputTarget {
    case .source:
      return nil
    case .paper:
      return (
        max(1, Int((targetPaper.widthInches * Double(configuration.dpi)).rounded())),
        max(1, Int((targetPaper.heightInches * Double(configuration.dpi)).rounded()))
      )
    case .customPixels:
      guard customWidth > 0, customHeight > 0 else { return nil }
      return (customWidth, customHeight)
    }
  }

  func outputSummary(for configuration: ScanConfiguration) -> String {
    switch outputTarget {
    case .source:
      let cropWidth = crop.width.formatted(.percent.precision(.fractionLength(0)))
      let cropHeight = crop.height.formatted(.percent.precision(.fractionLength(0)))
      return String(localized: .postprocessOutputSummarySource(cropWidth, cropHeight))
    case .paper:
      let size = outputPixelSize(for: configuration)
      return String(
        localized: .postprocessOutputSummarySize(
          Int32(size?.width ?? 0), Int32(size?.height ?? 0), scaleMode.title))
    case .customPixels:
      let size = outputPixelSize(for: configuration)
      return String(
        localized: .postprocessOutputSummarySize(
          Int32(size?.width ?? 0), Int32(size?.height ?? 0), scaleMode.title))
    }
  }

  func estimatedOutputBytes(
    for configuration: ScanConfiguration,
    inputWidth: Int? = nil,
    inputHeight: Int? = nil
  ) -> Int? {
    let outputWidth: Int
    let outputHeight: Int
    if let requested = outputPixelSize(for: configuration) {
      outputWidth = requested.width
      outputHeight = requested.height
    } else {
      let sourceWidth = inputWidth ?? configuration.pixelWidth(for: .device)
      let sourceHeight = inputHeight ?? configuration.pixelHeight(for: .device)
      outputWidth = max(1, Int((Double(sourceWidth) * crop.width).rounded()))
      outputHeight = max(1, Int((Double(sourceHeight) * crop.height).rounded()))
    }
    let bytesPerSample = configuration.bitDepth == .sixteen ? 2 : 1
    let rowBytes: Int
    switch configuration.colorMode {
    case .binary:
      rowBytes = (outputWidth + 7) / 8
    case .grayscale:
      rowBytes = outputWidth * bytesPerSample
    case .rgb:
      rowBytes = outputWidth * 3 * bytesPerSample
    }
    let (rowProduct, overflow) = rowBytes.multipliedReportingOverflow(by: outputHeight)
    return overflow ? nil : rowProduct
  }

  func validationMessage(
    for configuration: ScanConfiguration,
    inputWidth: Int? = nil,
    inputHeight: Int? = nil
  ) -> String? {
    guard crop.isValid else {
      return String(localized: .postprocessValidationCrop)
    }
    if outputTarget == .customPixels {
      guard customWidth > 0, customHeight > 0, customWidth <= 65_535, customHeight <= 65_535 else {
        return String(localized: .postprocessValidationOutputSize)
      }
    }
    if let bytes = estimatedOutputBytes(
      for: configuration, inputWidth: inputWidth, inputHeight: inputHeight),
      bytes > ScanConfiguration.maxRealOutputBytes
    {
      return String(localized: .validationBufferLimit)
    }
    return nil
  }

  var shortDescription: String {
    let defaults = ScannerDefaults.recipe
    if !auto.isNeutral { return String(localized: .postprocessModeAuto) }
    if backgroundNormalizationEnabled || !filters.isNeutral
      || unsharpAmount != defaults.unsharpAmount || gamma != defaults.gamma
    {
      return String(localized: .postprocessModeEnhanced)
    }
    return String(localized: .postprocessModeNeutral)
  }
}

extension AutoEnhancementSettings {
  fileprivate var isNeutral: Bool {
    self == ScannerDefaults.recipe.auto
  }
}

extension FilterEnhancementSettings {
  fileprivate var isNeutral: Bool {
    self == ScannerDefaults.recipe.filters
  }
}

struct ScanPreset: Identifiable {
  let id: String
  let title: String
  let subtitle: String
  let systemImage: String
  let configuration: ScanConfiguration
  let recipe: EditRecipe
  let isUserDefined: Bool

  static let builtIn: [ScanPreset] = [
    ScanPreset(
      id: "builtin.document",
      title: String(localized: .presetDocumentTitle),
      subtitle: String(localized: .presetDocumentSubtitle),
      systemImage: "doc.text",
      configuration: ScanConfiguration(),
      recipe: {
        var recipe = EditRecipe()
        recipe.auto.autoExposure = 0.35
        recipe.auto.colorRestoration = 0.25
        recipe.auto.ade = 0.35
        recipe.filters.descreen = 0.25
        recipe.unsharpAmount = 0.35
        return recipe
      }(),
      isUserDefined: false
    ),
    ScanPreset(
      id: "builtin.photo",
      title: String(localized: .presetPhotoTitle),
      subtitle: String(localized: .presetPhotoSubtitle),
      systemImage: "photo",
      configuration: {
        var configuration = ScanConfiguration()
        configuration.bitDepth = .sixteen
        configuration.dpi = 600
        configuration.paper = .photo4x6
        return configuration
      }(),
      recipe: {
        var recipe = EditRecipe()
        recipe.gamma = 1.05
        recipe.unsharpAmount = 0.2
        recipe.unsharpRadius = 1.2
        recipe.saturation = 0.05
        return recipe
      }(),
      isUserDefined: false
    ),
    ScanPreset(
      id: "builtin.line-art",
      title: String(localized: .presetLineArtTitle),
      subtitle: String(localized: .presetLineArtSubtitle),
      systemImage: "scribble.variable",
      configuration: {
        var configuration = ScanConfiguration()
        configuration.colorMode = .binary
        return configuration
      }(),
      recipe: {
        var recipe = EditRecipe()
        recipe.contrast = 0.15
        recipe.filters.descreen = 0.2
        recipe.orderedDither = true
        return recipe
      }(),
      isUserDefined: false
    ),
    ScanPreset(
      id: "builtin.archive",
      title: String(localized: .presetArchiveTitle),
      subtitle: String(localized: .presetArchiveSubtitle),
      systemImage: "archivebox",
      configuration: {
        var configuration = ScanConfiguration()
        configuration.bitDepth = .sixteen
        configuration.dpi = 1200
        return configuration
      }(),
      recipe: EditRecipe(),
      isUserDefined: false
    ),
  ]
}

struct UserPreset: Codable, Identifiable, Equatable {
  let id: UUID
  var name: String
  var configuration: ScanConfiguration
  var recipe: EditRecipe
  let createdAt: Date
}

struct PersistedSettings: Codable {
  var configuration: ScanConfiguration = ScanConfiguration()
  var recipe: EditRecipe = .neutral
  var backend: ScanBackend = ScannerDefaults.backend
  var processingBackend: ImageProcessingBackend = ScannerDefaults.processingBackend
  var rememberHistory: Bool = ScannerDefaults.rememberHistory

  init() {}

  init(
    configuration: ScanConfiguration,
    recipe: EditRecipe,
    backend: ScanBackend,
    processingBackend: ImageProcessingBackend,
    rememberHistory: Bool
  ) {
    self.configuration = configuration
    self.recipe = recipe
    self.backend = backend
    self.processingBackend = processingBackend
    self.rememberHistory = rememberHistory
  }

  private enum CodingKeys: String, CodingKey {
    case configuration
    case recipe
    case backend
    case processingBackend
    case rememberHistory
  }

  init(from decoder: Decoder) throws {
    let container = try decoder.container(keyedBy: CodingKeys.self)
    configuration =
      try container.decodeIfPresent(ScanConfiguration.self, forKey: .configuration)
      ?? ScanConfiguration()
    recipe = try container.decodeIfPresent(EditRecipe.self, forKey: .recipe) ?? .neutral
    backend =
      try container.decodeIfPresent(ScanBackend.self, forKey: .backend) ?? ScannerDefaults.backend
    processingBackend =
      try container.decodeIfPresent(ImageProcessingBackend.self, forKey: .processingBackend)
      ?? ScannerDefaults.processingBackend
    rememberHistory =
      try container.decodeIfPresent(Bool.self, forKey: .rememberHistory)
      ?? ScannerDefaults.rememberHistory
  }
}

struct ScanCapture: Identifiable {
  let id: UUID
  let createdAt: Date
  var configuration: ScanConfiguration
  let backend: ScanBackend
  let usedReducedSample: Bool
  let width: UInt32
  let height: UInt32
  let bitDepth: UInt32
  let channels: UInt32
  let rowStride: UInt32
  let pixelFormat: UInt32
  let rawPixels: Data
  let rawImage: CGImage
  let rawThumbnail: CGImage
  let shading: ScannerShadingMap?

  var rawByteCount: Int { rawPixels.count }

  var rawPixelSummary: String {
    String(
      localized: .scanPixelSummary(Int32(Int(width)), Int32(Int(height)), Int32(Int(bitDepth))))
  }

  var rawExportFileName: String {
    let formatter = DateFormatter()
    formatter.dateFormat = "yyyyMMdd-HHmmss"
    return "V30Scan-\(formatter.string(from: createdAt))-raw.png"
  }

  func rawPNGData() -> Data? {
    Self.pngData(for: rawImage)
  }

  static func pngData(for image: CGImage) -> Data? {
    let buffer = NSMutableData()
    guard
      let destination = CGImageDestinationCreateWithData(
        buffer,
        UTType.png.identifier as CFString,
        1,
        nil
      )
    else {
      return nil
    }
    CGImageDestinationAddImage(destination, image, nil)
    guard CGImageDestinationFinalize(destination) else {
      return nil
    }
    return buffer as Data
  }
}

struct ScanResult: Identifiable {
  var capture: ScanCapture
  var recipe: EditRecipe
  var processedImage: CGImage
  var processedThumbnail: CGImage
  var width: UInt32
  var height: UInt32
  var bitDepth: UInt32
  var channels: UInt32
  var rowStride: UInt32
  var pixelFormat: UInt32
  var processingBackend: ImageProcessingBackend? = nil

  var id: UUID { capture.id }
  var createdAt: Date { capture.createdAt }
  var configuration: ScanConfiguration { capture.configuration }
  var backend: ScanBackend { capture.backend }
  var usedReducedSample: Bool { capture.usedReducedSample }

  var processedByteCount: Int { Int(rowStride) * Int(height) }
  var byteCount: Int {
    let shadingBytes =
      capture.shading.map { ($0.dark.count + $0.gain.count) * MemoryLayout<Double>.size } ?? 0
    return capture.rawByteCount + processedByteCount + shadingBytes
  }

  var pixelSummary: String {
    String(
      localized: .scanPixelSummary(Int32(Int(width)), Int32(Int(height)), Int32(Int(bitDepth))))
  }

  var rawPixelSummary: String { capture.rawPixelSummary }
  var summary: String { configuration.summary }

  var exportFileName: String {
    let formatter = DateFormatter()
    formatter.dateFormat = "yyyyMMdd-HHmmss"
    return "V30Scan-\(formatter.string(from: createdAt)).png"
  }

  var rawExportFileName: String { capture.rawExportFileName }

  func pngData() -> Data? {
    Self.pngData(for: processedImage)
  }

  func rawPNGData() -> Data? {
    capture.rawPNGData()
  }

  static func pngData(for image: CGImage) -> Data? {
    let buffer = NSMutableData()
    guard
      let destination = CGImageDestinationCreateWithData(
        buffer,
        UTType.png.identifier as CFString,
        1,
        nil
      )
    else {
      return nil
    }
    CGImageDestinationAddImage(destination, image, nil)
    guard CGImageDestinationFinalize(destination) else {
      return nil
    }
    return buffer as Data
  }
}
