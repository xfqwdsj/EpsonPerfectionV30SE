import AppKit
import CryptoKit
import Foundation
import ImageIO
import UniformTypeIdentifiers

struct ScannerDeviceSummary: Equatable {
  let name: String
  let vendorID: UInt16
  let productID: UInt16
  let modelID: UInt16
  let firmwareSHA256: String

  static let fallback = ScannerDeviceSummary(
    name: "Epson Perfection V30 SE",
    vendorID: 0x04B8,
    productID: 0x0139,
    modelID: 0x008B,
    firmwareSHA256: ""
  )
}

struct ScannerUSBDevice: Identifiable, Equatable {
  let vendorID: UInt16
  let productID: UInt16
  let busNumber: UInt8
  let address: UInt8
  let product: String
  let serial: String

  var id: String { "\(vendorID):\(productID):\(busNumber):\(address)" }
  var displayName: String { product.isEmpty ? "Epson Perfection V30 SE" : product }
  var locationSummary: String {
    String(localized: .connectionLocation(UInt32(busNumber), UInt32(address)))
  }
}

struct ScannerPixelBuffer {
  let width: UInt32
  let height: UInt32
  let bitDepth: UInt32
  let channels: UInt32
  let rowStride: UInt32
  let pixelFormat: UInt32
  let pixels: Data
  let cgImage: CGImage
  let thumbnail: CGImage
}

struct ScannerProcessedImage {
  let buffer: ScannerPixelBuffer
  let backendUsed: ImageProcessingBackend
}

struct ScannerRawScan {
  let buffer: ScannerPixelBuffer
  let shading: ScannerShadingMap?
}

enum ScannerCoreFailure: Sendable {
  case invalidImageDimensions
  case unsupportedBitDepth
  case binaryRequiresGrayscale
  case imageCreationFailed
  case shadingLookupEmpty
  case rawCaptureEmpty
  case bufferSizeMismatch
  case outputSizeMismatch
  case unrecognizedProcessingBackend
}

enum ScannerDiagnosticPayload: Sendable, Equatable {
  case none
  case path(String)
  case size(expected: UInt64, actual: UInt64)
  case libusb(operation: UInt32, code: Int32)
  case usbTransfer(direction: UInt32, timeoutMilliseconds: Int64, code: Int32, bounded: Bool)
  case range(value: Double, minimum: Double, maximum: Double, bounded: Bool)
  case image(width: UInt32, height: UInt32, channels: UInt32, bitDepth: UInt32)
  case scanGeometry(
    xDPI: UInt32, yDPI: UInt32, left: UInt32, top: UInt32, width: UInt32, height: UInt32)
  case protocolResponse(command: UInt8, expected: UInt8, actual: UInt8)
  case rows(received: UInt32, expected: UInt32)
  case usbDevice(
    expectedVendorID: UInt16,
    expectedProductID: UInt16,
    actualVendorID: UInt16,
    actualProductID: UInt16,
    lastOperation: UInt32,
    lastErrorCode: Int32
  )
  case platform(code: Int64)
  case allowedValues(value: Int64, values: [Int64])
}

struct ScannerDiagnostic: Sendable, Equatable {
  let id: ScannerDiagnosticID
  let payload: ScannerDiagnosticPayload
}

struct ScannerCallResult: Sendable {
  let status: ScannerStatus
  let diagnostic: ScannerDiagnostic
}

private func copyDiagnostic(_ raw: scanner_diagnostic, ownedText: UnsafeMutablePointer<CChar>?)
  -> ScannerDiagnostic
{
  let payload: ScannerDiagnosticPayload
  switch raw.payload_kind {
  case .none:
    payload = .none
  case .path:
    if let ownedText {
      let bytes = UnsafeBufferPointer(
        start: UnsafeRawPointer(ownedText).assumingMemoryBound(to: UInt8.self),
        count: Int(raw.path.length)
      )
      payload = .path(String(decoding: bytes, as: UTF8.self))
    } else {
      payload = .none
    }
  case .size:
    payload = .size(expected: raw.size.expected, actual: raw.size.actual)
  case .libusb:
    payload = .libusb(operation: raw.libusb.operation.rawValue, code: raw.libusb.error_code)
  case .usbTransfer:
    payload = .usbTransfer(
      direction: raw.transfer.direction.rawValue,
      timeoutMilliseconds: raw.transfer.timeout_ms,
      code: raw.transfer.error_code,
      bounded: raw.transfer.bounded != 0
    )
  case .range:
    payload = .range(
      value: raw.range.value,
      minimum: raw.range.minimum,
      maximum: raw.range.maximum,
      bounded: raw.range.bounded != 0
    )
  case .image:
    payload = .image(
      width: raw.image.width,
      height: raw.image.height,
      channels: raw.image.channels,
      bitDepth: raw.image.bit_depth
    )
  case .scanGeometry:
    payload = .scanGeometry(
      xDPI: raw.scan_geometry.x_dpi,
      yDPI: raw.scan_geometry.y_dpi,
      left: raw.scan_geometry.left,
      top: raw.scan_geometry.top,
      width: raw.scan_geometry.width,
      height: raw.scan_geometry.height
    )
  case .protocol:
    payload = .protocolResponse(
      command: raw.protocol.command,
      expected: raw.protocol.expected,
      actual: raw.protocol.actual
    )
  case .rows:
    payload = .rows(received: raw.rows.received, expected: raw.rows.expected)
  case .usbDevice:
    payload = .usbDevice(
      expectedVendorID: raw.usb_device.expected_vendor_id,
      expectedProductID: raw.usb_device.expected_product_id,
      actualVendorID: raw.usb_device.actual_vendor_id,
      actualProductID: raw.usb_device.actual_product_id,
      lastOperation: raw.usb_device.last_operation.rawValue,
      lastErrorCode: raw.usb_device.last_error_code
    )
  case .platform:
    payload = .platform(code: raw.platform.code)
  case .allowedValues:
    let rawValues = raw.allowed_values
    let count = rawValues.count
    if count == 0 {
      payload = .allowedValues(value: rawValues.value, values: [])
    } else if count > 0, let values = rawValues.values {
      let copied = Array(UnsafeBufferPointer(start: values, count: count))
      payload = .allowedValues(value: rawValues.value, values: copied)
    } else {
      payload = .none
    }
  }
  return ScannerDiagnostic(id: raw.id, payload: payload)
}

func takeScannerResult(_ result: inout scanner_result) -> ScannerCallResult {
  let copy = copyDiagnostic(result.diagnostic, ownedText: result.owned_text)
  let status = result.status
  scanner_result_free(&result)
  return ScannerCallResult(status: status, diagnostic: copy)
}

@inline(__always)
private func discardScannerResult(_ result: scanner_result) {
  var copy = result
  scanner_result_free(&copy)
}

private enum ScannerDiagnosticText {
  static func localized(_ diagnostic: ScannerDiagnostic) -> String {
    switch diagnostic.id {
    case .firmwareOpenFailed:
      if case .path(let path) = diagnostic.payload {
        return String(localized: .errorDetailFirmwareOpenFailed(path))
      }
      return String(localized: .errorDetailInvalidArgument)
    case .none, .pngEncodeFailed, .pnmHeaderWriteFailed, .pnmPixelsWriteFailed,
      .outputFileOpenFailed,
      .outputFileFlushFailed, .gpuMetalUnavailable, .gpuMetalNotCompiled, .gpuProcessingUnavailable,
      .scanCancelled, .gpuMetalDeviceUnavailable, .gpuMetalQueueFailed, .gpuMetalLibraryFailed,
      .gpuMetalFunctionMissing, .gpuMetalPipelineCreationFailed:
      return ""
    case .outOfMemory, .handleAllocationFailed, .pngAllocationFailed, .gpuBufferAllocationFailed,
      .usbHostBufferTooLarge:
      return String(localized: .errorDetailOutOfMemory)
    case .unexpectedException:
      return String(localized: .errorDetailUnexpectedException)
    case .nullPointer, .invalidHandle, .invalidBackendKind, .internalInvariant,
      .unsupportedOutputExtension, .unknownColorMode, .dpiOutOfRange, .invalidBlockLines,
      .unknownScanFlags, .unknownScaleMode, .unknownOutputColorMode, .invalidPixelFormat,
      .imageChannelsMismatch, .imagePixelsNull, .rgbOutputRequiresRgb,
      .grayscaleOutputRequiresRgbOrGray, .iccProfilePointerRequired, .iccProfileTooLarge,
      .unknownProcessingBackend, .shadingParametersInconsistent, .shadingArraysRequired,
      .processedShapeMismatch, .pnmRequiresRgb, .iccTransformRequiresRgb,
      .grayscaleConversionRequiresRgb, .darkWhiteLevelsPairRequired, .normalizedCropInvalid,
      .scaleModeInvalidForResize, .calibrationRequiresGrayOrRgb, .calibrationVectorsIncomplete,
      .calibrationLevelsInvalid, .calibrationStrengthInvalid, .shadingDimensionsMismatch,
      .shadingArraysMismatch, .backgroundNormalizationStrengthInvalid,
      .backgroundNormalizationScaleInvalid, .backgroundNormalizationSmoothingInvalid,
      .backgroundNormalizationInkProtectionInvalid, .backgroundNormalizationColorToleranceInvalid,
      .colorMatrixRequiresRgb,
      .gammaInvalid, .toneLevelsInvalid, .colorAdjustmentsInvalid, .unsharpAmountInvalid,
      .unsharpRadiusInvalid, .descreenStrengthInvalid, .grainReductionStrengthInvalid,
      .dustRemovalStrengthInvalid, .backlightCorrectionStrengthInvalid,
      .autoExposureStrengthInvalid,
      .colorRestorationStrengthInvalid, .adeStrengthInvalid, .unsharpKernelTooLarge,
      .gpuImageTooLargeForSampling, .gpuDispatchLimitsExceeded, .gpuBufferRequestTooLarge,
      .gpuBufferWriteOutOfBounds, .gpuBufferReadOutOfBounds, .gpuKernelParametersTooLarge,
      .gpuShadingCoordinatesTooLarge, .deviceInfoBlockSizeInvalid, .firmwareRequired,
      .invalidOutputViewPointer, .invalidScanOptionsPointer, .invalidImageViewPointer,
      .invalidRequiredSizePointer, .invalidShadingOutputPointer, .invalidAvailabilityPointer,
      .invalidBufferOutputPointer, .invalidDeviceInfoOutputPointer, .codecFormatInvalid:
      return String(localized: .errorDetailInvalidArgument)
    case .backendFactoryMissing, .backendFactoryNullTransport:
      return String(localized: .errorDetailUsbBackendMissing)
    case .invalidBitDepth, .imageBitDepthMismatch:
      return String(localized: .errorDetailUnsupportedBitDepth)
    case .invalidScanDimensions, .invalidImageDimensions, .imageSizeOverflow,
      .outputViewSizeOverflow,
      .sourceDimensionsInvalid, .outputDimensionsInvalid, .gpuImageDimensionsInvalid,
      .gpuImageSizeOverflow, .gpuOutputEmpty:
      return String(localized: .errorDetailInvalidImageDimensions)
    case .nonSquareDpi:
      return String(localized: .errorDetailSquarePixelsRequired)
    case .unsupportedDpi:
      return String(localized: .errorDetailUnsupportedDPI)
    case .scanCoordinatesOutOfRange:
      return String(localized: .errorDetailCoordinatesOutOfRange)
    case .imageRowStrideTooSmall, .imageBufferTooSmall, .shadingSizeOverflow, .outputBufferTooSmall,
      .processedSizeExceedsCapacity, .imagePixelSizeMismatch:
      return String(localized: .errorDetailBufferSizeMismatch)
    case .pnmRequiresGrayOrBinary, .binaryAlreadySingleChannel, .binaryResizeUnsupported,
      .gpuBinaryInputUnsupported:
      return String(localized: .errorDetailBinaryRequiresGrayscale)
    case .imageCreationFailed, .pngDimensionsLimitExceeded, .lcmsProfileOpenFailed,
      .lcmsTransformFailed,
      .gpuPipelineUnavailable, .gpuCommandEncoderFailed, .gpuCommandBufferFailed:
      return String(localized: .errorDetailImageCreationFailed)
    case .firmwareTooShort:
      return String(localized: .errorDetailFirmwareTooShort)
    case .firmwareInvalidContainer:
      return String(localized: .errorDetailFirmwareInvalidContainer)
    case .firmwareHashMismatch:
      return String(localized: .errorDetailFirmwareHashMismatch)
    case .firmwareReferenceRejected:
      return String(localized: .errorDetailFirmwareReferenceRejected)
    case .firmwareUnrecognized:
      return String(localized: .errorDetailFirmwareUnrecognized)
    case .firmwareSizeQueryFailed:
      return String(localized: .errorDetailFirmwareSizeFailed)
    case .firmwareReadFailed:
      return String(localized: .errorDetailFirmwareReadFailed)
    case .transportNull, .deviceAlreadyOpen, .deviceNotInitialized, .deviceNotOpen, .usbPidMismatch,
      .usbDeviceNull, .usbTransportAlreadyOpen, .usbNoMatchingDevice, .usbTransportNotOpen,
      .mockDeviceMismatch:
      return String(localized: .errorDetailUsbDeviceUnavailable)
    case .usbWriteNoProgress, .usbReadNoProgress:
      return String(localized: .errorDetailUsbTransferStalled)
    case .commandNotAcknowledged:
      return String(localized: .errorDetailCommandNotAcknowledged)
    case .commandUnexpectedResponse:
      return String(localized: .errorDetailUnexpectedResponse)
    case .deviceBusyStatusPoll, .deviceBusyReadinessPoll:
      return String(localized: .errorDetailDeviceBusy)
    case .readinessRecovery:
      return String(localized: .errorDetailReadinessRecovery)
    case .imageChunkSizeMismatch:
      return String(localized: .errorDetailChunkSizeMismatch)
    case .imageChunkFatalStatus:
      return String(localized: .errorDetailImageChunkError)
    case .nativeScanIncomplete:
      return String(localized: .errorDetailIncompleteImage)
    case .scanAreaOutOfBounds:
      return String(localized: .errorDetailScanAreaOutOfBounds)
    case .libusbDescriptorFailed:
      return String(localized: .errorDetailUsbDescriptorFailed)
    case .usbNoBulkEndpoints, .libusbBulkCancelled, .usbWriteTooLarge, .usbReadTooLarge,
      .usbNegativeTimeout, .usbReadCancelled, .usbNoInterfaceEndpoints, .mockTransportNotOpen,
      .mockTransportCancelled:
      return String(localized: .errorDetailUsbIOError)
    case .libusbBulkTimeout:
      return String(localized: .errorDetailUsbTransferTimeout)
    case .usbDeviceDisconnected:
      return String(localized: .errorDetailUsbDeviceDisconnected)
    case .libusbBulkFailed, .libusbBulkFailedWithTransfer:
      return String(localized: .errorDetailUsbTransferFailed)
    case .libusbInitFailed, .libusbContextUninitialized:
      return String(localized: .errorDetailLibusbInitFailed)
    case .libusbDeviceListFailed:
      return String(localized: .errorDetailUsbDeviceListFailed)
    case .libusbResetFailed:
      return String(localized: .errorDetailUsbResetFailed)
    case .shadingMapUnavailable:
      return String(localized: .errorDetailShadingLookupEmpty)
    }
  }
}

enum ScannerCoreError: LocalizedError {
  case createFailed(ScanBackend, ScannerDiagnostic)
  case openFailed(backend: ScanBackend, status: ScannerStatus, diagnostic: ScannerDiagnostic)
  case sizeQueryFailed(ScannerDiagnostic)
  case scanFailed(ScannerDiagnostic)
  case imageFailed(ScannerCoreFailure)
  case postProcessFailed(ScannerCoreFailure)
  case postProcessCoreFailed(ScannerDiagnostic)
  case enumerationFailed(ScannerDiagnostic)
  case cancelled

  var errorDescription: String? {
    switch self {
    case .createFailed(let backend, let diagnostic):
      return message(
        backend == .mock ? String(localized: .errorCreateCore) : String(localized: .errorCreateUsb),
        detail: ScannerDiagnosticText.localized(diagnostic)
      )
    case .openFailed(let backend, let status, let diagnostic):
      if backend == .mock {
        return message(
          String(localized: .errorOpenMock), detail: ScannerDiagnosticText.localized(diagnostic))
      }
      let base: String
      switch status {
      case .firmwareRequired:
        base = String(localized: .errorFirmwareRequired)
      case .firmwareMismatch:
        base = String(localized: .errorFirmwareMismatch)
      case .deviceMismatch:
        base = String(localized: .errorNoMatchingDevice)
      case .io, .timeout:
        base = String(localized: .errorOpenUsb)
      case .ok, .invalidArgument, .notSupported, .cancelled, .protocol, .outOfMemory, .image,
        .internal,
        .bufferTooSmall:
        base = String(localized: .errorOpenGeneric)
      }
      return message(base, detail: ScannerDiagnosticText.localized(diagnostic))
    case .sizeQueryFailed(let diagnostic):
      return message(
        String(localized: .errorBufferSize), detail: ScannerDiagnosticText.localized(diagnostic))
    case .scanFailed(let diagnostic):
      return message(
        String(localized: .errorScanIncomplete), detail: ScannerDiagnosticText.localized(diagnostic)
      )
    case .imageFailed(let failure):
      return message(String(localized: .errorPreviewImage), detail: localized(failure))
    case .postProcessFailed(let failure):
      return message(String(localized: .errorPostprocessFailed), detail: localized(failure))
    case .postProcessCoreFailed(let diagnostic):
      return message(
        String(localized: .errorPostprocessFailed),
        detail: ScannerDiagnosticText.localized(diagnostic)
      )
    case .enumerationFailed(let diagnostic):
      return message(
        String(localized: .errorEnumerateUsb),
        detail: ScannerDiagnosticText.localized(diagnostic)
      )
    case .cancelled:
      return String(localized: .scanCanceled)
    }
  }

  private func message(_ base: String, detail: String) -> String {
    guard !detail.isEmpty else { return base }
    return String(localized: .errorWithDetail(base, detail))
  }

  private func localized(_ failure: ScannerCoreFailure) -> String {
    switch failure {
    case .invalidImageDimensions:
      return String(localized: .errorDetailInvalidImageDimensions)
    case .unsupportedBitDepth:
      return String(localized: .errorDetailUnsupportedBitDepth)
    case .binaryRequiresGrayscale:
      return String(localized: .errorDetailBinaryRequiresGrayscale)
    case .imageCreationFailed:
      return String(localized: .errorDetailImageCreationFailed)
    case .shadingLookupEmpty:
      return String(localized: .errorDetailShadingLookupEmpty)
    case .rawCaptureEmpty:
      return String(localized: .errorDetailRawCaptureEmpty)
    case .bufferSizeMismatch:
      return String(localized: .errorDetailBufferSizeMismatch)
    case .outputSizeMismatch:
      return String(localized: .errorDetailOutputSizeMismatch)
    case .unrecognizedProcessingBackend:
      return ""
    }
  }
}

private final class ScanCallbackState: @unchecked Sendable {
  private let lock = NSLock()
  private var cancellationRequested = false
  private let progressHandler: @Sendable (Double, UInt32, UInt32) -> Void

  init(progressHandler: @escaping @Sendable (Double, UInt32, UInt32) -> Void) {
    self.progressHandler = progressHandler
  }

  func update(_ progress: scanner_scan_progress) {
    progressHandler(progress.fraction, progress.rows_received, progress.total_rows)
  }

  func cancel() {
    lock.lock()
    cancellationRequested = true
    lock.unlock()
  }

  var isCancelled: Bool {
    lock.lock()
    defer { lock.unlock() }
    return cancellationRequested
  }
}

/// Thread-safe cancellation token for one asynchronous C ABI scan.
final class ScanOperation: @unchecked Sendable {
  private let lock = NSLock()
  private var handle: OpaquePointer?
  private var callbackState: ScanCallbackState?
  private var cancellationRequested = false

  fileprivate func attach(handle: OpaquePointer, callbackState: ScanCallbackState) {
    lock.lock()
    self.handle = handle
    self.callbackState = callbackState
    let shouldCancel = cancellationRequested
    if shouldCancel {
      callbackState.cancel()
      discardScannerResult(scanner_handle_cancel(handle))
    }
    lock.unlock()
  }

  func cancel() {
    lock.lock()
    cancellationRequested = true
    callbackState?.cancel()
    if let handle {
      discardScannerResult(scanner_handle_cancel(handle))
    }
    lock.unlock()
  }

  fileprivate var isCancellationRequested: Bool {
    lock.lock()
    defer { lock.unlock() }
    return cancellationRequested || (callbackState?.isCancelled ?? false)
  }

  fileprivate func finish(handle: OpaquePointer) {
    lock.lock()
    if self.handle == handle {
      discardScannerResult(scanner_handle_close(handle))
      scanner_handle_destroy(handle)
      self.handle = nil
      self.callbackState = nil
    }
    lock.unlock()
  }
}

private let scannerProgressCallback:
  @convention(c) (
    UnsafePointer<scanner_scan_progress>?,
    UnsafeMutableRawPointer?
  ) -> Void = { progressPointer, contextPointer in
    guard let progressPointer, let contextPointer else { return }
    let state = Unmanaged<ScanCallbackState>.fromOpaque(contextPointer).takeUnretainedValue()
    state.update(progressPointer.pointee)
  }

private let scannerCancelCallback: @convention(c) (UnsafeMutableRawPointer?) -> Int32 = {
  contextPointer in
  guard let contextPointer else { return 0 }
  let state = Unmanaged<ScanCallbackState>.fromOpaque(contextPointer).takeUnretainedValue()
  return state.isCancelled ? 1 : 0
}

func makeImageBuffer(
  view: scanner_image_view,
  pixels: Data
) throws -> ScannerPixelBuffer {
  let width = Int(view.width)
  let height = Int(view.height)
  let rowStride = Int(view.row_stride)
  guard width > 0, height > 0, rowStride > 0 else {
    throw ScannerCoreError.imageFailed(.invalidImageDimensions)
  }

  let isRGB = view.channels == 3
  let bitsPerComponent: Int
  let bitsPerPixel: Int
  var bitmapInfo = CGBitmapInfo(rawValue: CGImageAlphaInfo.none.rawValue)

  switch view.bit_depth {
  case 16:
    bitsPerComponent = 16
    bitsPerPixel = isRGB ? 48 : 16
    // Core image buffers store each sample as a little-endian uint16.
    bitmapInfo.insert(.byteOrder16Little)
  case 8:
    bitsPerComponent = 8
    bitsPerPixel = isRGB ? 24 : 8
  case 1:
    bitsPerComponent = 1
    bitsPerPixel = 1
  default:
    throw ScannerCoreError.imageFailed(.unsupportedBitDepth)
  }

  guard !isRGB || view.bit_depth != 1 else {
    throw ScannerCoreError.imageFailed(.binaryRequiresGrayscale)
  }
  guard let provider = CGDataProvider(data: pixels as CFData) else {
    throw ScannerCoreError.imageFailed(.imageCreationFailed)
  }
  let colorSpace = isRGB ? CGColorSpaceCreateDeviceRGB() : CGColorSpaceCreateDeviceGray()
  guard
    let cgImage = CGImage(
      width: width,
      height: height,
      bitsPerComponent: bitsPerComponent,
      bitsPerPixel: bitsPerPixel,
      bytesPerRow: rowStride,
      space: colorSpace,
      bitmapInfo: bitmapInfo,
      provider: provider,
      decode: nil,
      shouldInterpolate: view.bit_depth != 1,
      intent: .defaultIntent
    )
  else {
    throw ScannerCoreError.imageFailed(.imageCreationFailed)
  }
  return ScannerPixelBuffer(
    width: view.width,
    height: view.height,
    bitDepth: view.bit_depth,
    channels: view.channels,
    rowStride: view.row_stride,
    pixelFormat: view.pixel_format.0,
    pixels: pixels,
    cgImage: cgImage,
    thumbnail: makeThumbnail(from: cgImage)
  )
}

/// Decode a fixed-size C character array without reading beyond its storage.
func decodeCString<Field>(_ field: Field) -> String {
  withUnsafeBytes(of: field) { bytes in
    String(decoding: bytes.prefix { $0 != 0 }, as: UTF8.self)
  }
}

private func makeThumbnail(from image: CGImage, maxPixelSize: Int = 240) -> CGImage {
  let longestEdge = max(image.width, image.height)
  guard longestEdge > maxPixelSize else { return image }
  let scale = Double(maxPixelSize) / Double(longestEdge)
  let width = max(1, Int((Double(image.width) * scale).rounded()))
  let height = max(1, Int((Double(image.height) * scale).rounded()))
  guard
    let context = CGContext(
      data: nil,
      width: width,
      height: height,
      bitsPerComponent: 8,
      bytesPerRow: width * 4,
      space: CGColorSpaceCreateDeviceRGB(),
      bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue
    )
  else {
    return image
  }
  context.interpolationQuality = .medium
  context.draw(image, in: CGRect(x: 0, y: 0, width: width, height: height))
  return context.makeImage() ?? image
}

/// Small Swift wrapper around the scanner C ABI and its transport backend registry.
final class ScannerCoreService: Sendable {
  static let shared = ScannerCoreService()

  private let scanQueue = DispatchQueue(
    label: "top.ltfan.V30Scan.scanner-core",
    qos: .userInitiated
  )
  private let renderQueue = DispatchQueue(
    label: "top.ltfan.V30Scan.postprocess",
    qos: .userInitiated
  )
  private let transportStatuses: [ScanBackend: ScannerTransportBackendStatus]

  private init() {
    var statuses: [ScanBackend: ScannerTransportBackendStatus] = [:]
    for backend in ScanBackend.allCases {
      var info = scanner_transport_backend_info()
      var result = scanner_transport_backend_try_install(backend.cValue, &info)
      scanner_result_free(&result)
      statuses[backend] = ScannerTransportBackendStatus(
        backend: backend,
        compiled: info.compiled != 0,
        installed: info.installed != 0,
        available: info.available != 0
      )
    }
    transportStatuses = statuses
  }

  func availableBackends() -> [ScanBackend] {
    ScanBackend.allCases.filter { transportStatuses[$0]?.available == true }
  }

  func backendStatusSnapshot() -> [ScannerTransportBackendStatus] {
    ScanBackend.allCases.compactMap { transportStatuses[$0] }
  }

  func isBackendAvailable(_ backend: ScanBackend) -> Bool {
    transportStatuses[backend]?.available == true
  }

  func processingBackendAvailable(_ backend: ImageProcessingBackend) -> Bool {
    var available: Int32 = 0
    var result = scanner_image_processing_backend_available(backend.cValue, &available)
    let outcome = takeScannerResult(&result)
    return outcome.status == .ok && available != 0
  }

  func deviceSummary(backend: ScanBackend = .device, firmwarePath: String? = nil)
    -> ScannerDeviceSummary
  {
    makeDeviceSummary(backend: backend, firmwarePath: firmwarePath) ?? .fallback
  }

  private func makeDeviceSummary(backend: ScanBackend, firmwarePath: String?)
    -> ScannerDeviceSummary?
  {
    guard isBackendAvailable(backend) else {
      return nil
    }
    var handle: OpaquePointer?
    let createOutcome = createHandle(backend: backend, firmwarePath: firmwarePath, handle: &handle)
    guard createOutcome.status == .ok, let handle else {
      return nil
    }
    defer { scanner_handle_destroy(handle) }

    var info = scanner_device_info()
    var infoResult = scanner_handle_get_info(handle, &info)
    let infoOutcome = takeScannerResult(&infoResult)
    guard infoOutcome.status == .ok else {
      return nil
    }
    let name = decodeCString(info.name)
    let firmware = decodeCString(info.firmware_sha256)
    return ScannerDeviceSummary(
      name: name.isEmpty ? ScannerDeviceSummary.fallback.name : name,
      vendorID: info.vendor_id,
      productID: info.product_id,
      modelID: info.model_id,
      firmwareSHA256: firmware
    )
  }

  func enumerateV30SeDevices() -> Result<[ScannerUSBDevice], Error> {
    var required = 0
    var query = scanner_libusb_enumerate_devices(0x04B8, 0x0139, nil, 0, &required)
    let queryOutcome = takeScannerResult(&query)
    guard queryOutcome.status == .ok else {
      return .failure(ScannerCoreError.enumerationFailed(queryOutcome.diagnostic))
    }
    guard required > 0 else {
      return .success([])
    }

    var raw = [scanner_libusb_device_info](repeating: scanner_libusb_device_info(), count: required)
    var count = 0
    var result: scanner_result?
    raw.withUnsafeMutableBufferPointer { buffer in
      guard let baseAddress = buffer.baseAddress else { return }
      result = scanner_libusb_enumerate_devices(
        0x04B8,
        0x0139,
        baseAddress,
        buffer.count,
        &count
      )
    }
    guard var result else {
      return .failure(
        ScannerCoreError.enumerationFailed(
          ScannerDiagnostic(id: .nullPointer, payload: .none)
        )
      )
    }
    let outcome = takeScannerResult(&result)
    guard outcome.status == .ok else {
      return .failure(ScannerCoreError.enumerationFailed(outcome.diagnostic))
    }
    let devices = (0..<min(count, raw.count)).map { index -> ScannerUSBDevice in
      let info = raw[index]
      return ScannerUSBDevice(
        vendorID: info.vendor_id,
        productID: info.product_id,
        busNumber: info.bus_number,
        address: info.address,
        product: decodeCString(info.product),
        serial: decodeCString(info.serial)
      )
    }
    return .success(devices)
  }

  private func createHandle(
    backend: ScanBackend,
    firmwarePath: String?,
    handle: inout OpaquePointer?
  ) -> ScannerCallResult {
    if backend == .device, let firmwarePath, !firmwarePath.isEmpty {
      var result = firmwarePath.withCString { path in
        scanner_handle_create(backend.backendKind, path, 0, &handle)
      }
      return takeScannerResult(&result)
    }
    var result = scanner_handle_create(backend.backendKind, nil, 0, &handle)
    return takeScannerResult(&result)
  }

  func scan(
    configuration: ScanConfiguration,
    pixelWidth: Int,
    pixelHeight: Int,
    backend: ScanBackend,
    firmwarePath: String?,
    progress: @escaping @Sendable (Double, UInt32, UInt32) -> Void,
    completion: @escaping @Sendable (Result<ScannerRawScan, Error>) -> Void
  ) -> ScanOperation {
    let operation = ScanOperation()
    scanQueue.async {
      var handle: OpaquePointer?
      let resolvedFirmwarePath = backend == .device ? firmwarePath : nil
      let createOutcome = self.createHandle(
        backend: backend,
        firmwarePath: resolvedFirmwarePath,
        handle: &handle
      )
      guard createOutcome.status == .ok, let handle else {
        completion(
          .failure(
            ScannerCoreError.createFailed(backend, createOutcome.diagnostic)
          )
        )
        return
      }

      let callbackState = ScanCallbackState(progressHandler: progress)
      operation.attach(handle: handle, callbackState: callbackState)

      if operation.isCancellationRequested {
        operation.finish(handle: handle)
        completion(.failure(ScannerCoreError.cancelled))
        return
      }

      var openResult = scanner_handle_open(handle)
      let openOutcome = takeScannerResult(&openResult)
      guard openOutcome.status == .ok else {
        operation.finish(handle: handle)
        completion(
          .failure(
            ScannerCoreError.openFailed(
              backend: backend,
              status: openOutcome.status,
              diagnostic: openOutcome.diagnostic
            )
          )
        )
        return
      }

      var options = scanner_scan_options()
      options.color_mode = SCANNER_COLOR_RGB
      options.bit_depth = UInt32(configuration.bitDepth.rawValue)
      options.x_dpi = UInt32(configuration.dpi)
      options.y_dpi = UInt32(configuration.dpi)
      options.left = 0
      options.top = 0
      options.width = UInt32(pixelWidth)
      options.height = UInt32(pixelHeight)
      options.block_lines = configuration.blockLines
      options.flags = 0

      var sizeView = scanner_image_view()
      var requiredSize = 0
      var sizeResult = scanner_handle_scan(
        handle,
        &options,
        &sizeView,
        nil,
        0,
        &requiredSize,
        nil,
        nil,
        nil,
        nil
      )
      let sizeOutcome = takeScannerResult(&sizeResult)
      guard sizeOutcome.status == .ok, requiredSize > 0 else {
        operation.finish(handle: handle)
        completion(
          .failure(
            ScannerCoreError.sizeQueryFailed(sizeOutcome.diagnostic)
          )
        )
        return
      }

      if operation.isCancellationRequested {
        operation.finish(handle: handle)
        completion(.failure(ScannerCoreError.cancelled))
        return
      }

      var pixels = Data(count: requiredSize)
      var imageView = scanner_image_view()
      var finalSize = requiredSize
      let context = Unmanaged.passUnretained(callbackState).toOpaque()
      let scanOutcome = pixels.withUnsafeMutableBytes { rawBuffer -> ScannerCallResult in
        guard let baseAddress = rawBuffer.bindMemory(to: UInt8.self).baseAddress else {
          return ScannerCallResult(
            status: .invalidArgument,
            diagnostic: ScannerDiagnostic(id: .nullPointer, payload: .none)
          )
        }
        var result = scanner_handle_scan(
          handle,
          &options,
          &imageView,
          baseAddress,
          requiredSize,
          &finalSize,
          scannerProgressCallback,
          context,
          scannerCancelCallback,
          context
        )
        return takeScannerResult(&result)
      }

      let cancelled = operation.isCancellationRequested
      let shading =
        (cancelled || scanOutcome.status != .ok)
        ? nil
        : self.readShadingMap(handle: handle)
      operation.finish(handle: handle)

      if cancelled || scanOutcome.status == .cancelled {
        completion(.failure(ScannerCoreError.cancelled))
        return
      }
      guard scanOutcome.status == .ok else {
        completion(.failure(ScannerCoreError.scanFailed(scanOutcome.diagnostic)))
        return
      }
      if finalSize != imageView.pixels_size {
        completion(
          .failure(
            ScannerCoreError.scanFailed(
              ScannerDiagnostic(id: .imagePixelSizeMismatch, payload: .none)
            )
          )
        )
        return
      }

      do {
        let buffer = try makeImageBuffer(view: imageView, pixels: pixels)
        completion(.success(ScannerRawScan(buffer: buffer, shading: shading)))
      } catch {
        completion(.failure(error))
      }
    }
    return operation
  }

  private func readShadingMap(handle: OpaquePointer) -> ScannerShadingMap? {
    var info = scanner_shading_map_info()
    var required = 0
    var query = scanner_handle_get_shading_map(handle, &info, nil, nil, 0, &required)
    let queryOutcome = takeScannerResult(&query)
    guard queryOutcome.status == .ok, required > 0 else {
      return nil
    }
    var dark = [Double](repeating: 0, count: required)
    var gain = [Double](repeating: 0, count: required)
    let outcome = dark.withUnsafeMutableBufferPointer { darkBuffer in
      gain.withUnsafeMutableBufferPointer { gainBuffer -> ScannerCallResult in
        guard let darkBase = darkBuffer.baseAddress, let gainBase = gainBuffer.baseAddress else {
          return ScannerCallResult(
            status: .invalidArgument,
            diagnostic: ScannerDiagnostic(id: .nullPointer, payload: .none)
          )
        }
        var result = scanner_handle_get_shading_map(
          handle,
          &info,
          darkBase,
          gainBase,
          required,
          &required
        )
        return takeScannerResult(&result)
      }
    }
    guard outcome.status == .ok else { return nil }
    return ScannerShadingMap(
      width: info.width,
      channels: info.channels,
      dark: dark,
      gain: gain
    )
  }

  func render(
    capture: ScanCapture,
    recipe: EditRecipe,
    backend: ImageProcessingBackend,
    completion: @escaping @Sendable (Result<ScannerProcessedImage, Error>) -> Void
  ) -> UUID {
    let token = UUID()
    renderQueue.async {
      let result = Result {
        try renderCapturedImage(capture: capture, recipe: recipe, backend: backend)
      }
      completion(result)
    }
    return token
  }

  static func pngData(for result: ScanResult) -> Data? {
    result.pngData()
  }
}

/// Manages the user-selected firmware file and its security-scoped sandbox access.
final class FirmwareAccess {
  private static let bookmarkKey = "top.ltfan.V30Scan.firmwareBookmark"

  private(set) var url: URL?
  private var securityScopeActive = false

  init() {
    restore()
  }

  deinit {
    if securityScopeActive {
      url?.stopAccessingSecurityScopedResource()
    }
  }

  var path: String? { url?.path }

  @MainActor
  func chooseFromPanel() -> URL? {
    let panel = NSOpenPanel()
    panel.title = String(localized: .firmwarePanelTitle)
    panel.message = String(localized: .firmwarePanelMessage)
    panel.prompt = String(localized: .firmwarePanelPrompt)
    panel.allowedContentTypes = [.data]
    panel.allowsOtherFileTypes = true
    panel.canChooseDirectories = false
    panel.canChooseFiles = true
    panel.allowsMultipleSelection = false
    guard panel.runModal() == .OK else { return nil }
    return panel.url
  }

  func store(_ selectedURL: URL) {
    stopAccessIfNeeded()
    securityScopeActive = selectedURL.startAccessingSecurityScopedResource()
    url = selectedURL
    if let bookmark = try? selectedURL.bookmarkData(
      options: [.withSecurityScope],
      includingResourceValuesForKeys: nil,
      relativeTo: nil
    ) {
      UserDefaults.standard.set(bookmark, forKey: Self.bookmarkKey)
    }
  }

  func clear() {
    stopAccessIfNeeded()
    url = nil
    UserDefaults.standard.removeObject(forKey: Self.bookmarkKey)
  }

  static func sha256Hex(of url: URL) -> Result<String, Error> {
    do {
      let handle = try FileHandle(forReadingFrom: url)
      defer { try? handle.close() }
      var hasher = SHA256()
      while true {
        let chunk = try handle.read(upToCount: 1 << 20) ?? Data()
        if chunk.isEmpty {
          break
        }
        hasher.update(data: chunk)
      }
      let digest = hasher.finalize()
      return .success(digest.map { String(format: "%02x", $0) }.joined())
    } catch {
      return .failure(error)
    }
  }

  private func restore() {
    guard let bookmark = UserDefaults.standard.data(forKey: Self.bookmarkKey) else { return }
    var isStale = false
    do {
      let restored = try URL(
        resolvingBookmarkData: bookmark,
        options: [.withSecurityScope],
        relativeTo: nil,
        bookmarkDataIsStale: &isStale
      )
      securityScopeActive = restored.startAccessingSecurityScopedResource()
      url = restored
      if isStale,
        let refreshed = try? restored.bookmarkData(
          options: [.withSecurityScope],
          includingResourceValuesForKeys: nil,
          relativeTo: nil
        )
      {
        UserDefaults.standard.set(refreshed, forKey: Self.bookmarkKey)
      }
    } catch {
      UserDefaults.standard.removeObject(forKey: Self.bookmarkKey)
    }
  }

  private func stopAccessIfNeeded() {
    if securityScopeActive {
      url?.stopAccessingSecurityScopedResource()
    }
    securityScopeActive = false
  }
}
