import AppKit
import Combine
import Foundation
import UniformTypeIdentifiers

struct AppAlert: Identifiable {
  let id = UUID()
  let title: String
  let message: String
}

@MainActor
final class AppModel: ObservableObject {
  @Published var selectedSection: SidebarSection = .scan
  @Published var isSidebarPresented = true
  @Published var isInspectorPresented = true
  @Published var configuration = ScanConfiguration()
  @Published var recipe = EditRecipe()
  @Published private(set) var deviceInfo: ScannerDeviceSummary
  @Published var backend: ScanBackend = ScannerDefaults.backend
  @Published private(set) var availableBackends: [ScanBackend] = []
  @Published private(set) var backendStatuses: [ScannerTransportBackendStatus] = []
  @Published var processingBackend: ImageProcessingBackend = ScannerDefaults.processingBackend
  @Published private(set) var lastProcessingBackend: ImageProcessingBackend?
  @Published private(set) var metalProcessingAvailable = false
  @Published private(set) var connectionState: ScannerConnectionState = .searching
  @Published private(set) var usbDevices: [ScannerUSBDevice] = []
  @Published private(set) var isRefreshingDevices = false
  @Published private(set) var isScanning = false
  @Published private(set) var isRendering = false
  @Published private(set) var progress: Double = 0
  @Published private(set) var rowsReceived: UInt32 = 0
  @Published private(set) var totalRows: UInt32 = 0
  @Published private(set) var statusMessage: String = String(localized: .commonReady)
  @Published private(set) var currentResult: ScanResult?
  @Published private(set) var history: [ScanResult] = []
  @Published var selectedHistoryID: UUID?
  @Published var rememberHistory = ScannerDefaults.rememberHistory
  @Published var alert: AppAlert?
  @Published private(set) var firmwareName: String?
  @Published private(set) var firmwareSHA256: String?
  @Published private(set) var firmwareValidation: FirmwareValidationState = .none
  @Published private(set) var systemPapers: [PaperSpec] = []
  @Published private(set) var customPapers: [PaperSpec] = []
  @Published private(set) var userPresets: [UserPreset] = []
  @Published var showingPaperManager = false
  @Published var showingSavePreset = false
  @Published var isCropEditing = false
  @Published var previewShowsOriginal = false

  private let firmwareAccess = FirmwareAccess()
  private static let maxHistoryCount = 12
  private static let maxHistoryBytes = 384 * 1024 * 1024
  private var activeOperation: ScanOperation?
  private var activeScanID = UUID()
  private var activeDeviceRefreshID = UUID()
  private var previewShowsOriginalBeforeCrop = false
  private var refreshTimer: Timer?
  private var cancellables = Set<AnyCancellable>()
  private var pendingPersistWork: DispatchWorkItem?
  private var pendingRenderWork: DispatchWorkItem?
  private var renderGeneration = UUID()
  private var suppressRecipeChange = false

  init() {
    let persisted = AppPersistence.loadSettings()
    let core = ScannerCoreService.shared
    let statuses = core.backendStatusSnapshot()
    let available = statuses.filter(\.available).map(\.backend)
    let requestedBackend = persisted.backend
    let normalizedBackend =
      available.contains(requestedBackend)
      ? requestedBackend
      : (available.contains(.device) ? .device : (available.first ?? requestedBackend))
    configuration = persisted.configuration
    recipe = persisted.recipe
    backend = normalizedBackend
    availableBackends = available
    backendStatuses = statuses
    processingBackend = persisted.processingBackend
    rememberHistory = persisted.rememberHistory
    deviceInfo = core.deviceSummary(backend: normalizedBackend)
    metalProcessingAvailable = core.processingBackendAvailable(.metal)
    customPapers = PaperStore.loadCustomPapers()
    userPresets = AppPersistence.loadUserPresets()
    if configuration.paper.source == .custom,
      !customPapers.contains(where: { $0.id == configuration.paper.id })
    {
      configuration.paper = ScannerDefaults.scan.paper
    }
    if recipe.targetPaper.source == .custom,
      !customPapers.contains(where: { $0.id == recipe.targetPaper.id })
    {
      recipe.targetPaper = ScannerDefaults.recipe.targetPaper
    }
    if recipe.outputTarget == .customPixels,
      recipe.customWidth <= 0 || recipe.customHeight <= 0
    {
      recipe.customWidth = configuration.pixelWidth(for: backend)
      recipe.customHeight = configuration.pixelHeight(for: backend)
    }

    if let url = firmwareAccess.url {
      firmwareName = url.lastPathComponent
      validateFirmware(at: url)
    }

    bindPersistence()
    if normalizedBackend != requestedBackend {
      persistNow()
    }
    refreshTimer = Timer.scheduledTimer(withTimeInterval: 3.0, repeats: true) { [weak self] _ in
      DispatchQueue.main.async { [weak self] in
        self?.refreshDevicesIfNeeded()
      }
    }
    if let refreshTimer {
      RunLoop.main.add(refreshTimer, forMode: .common)
    }
    if backend == .mock {
      connectionState = .mock
    } else if availableBackends.contains(.device) {
      connectionState = .searching
      refreshDevices()
    } else {
      connectionState = .unavailable(String(localized: .connectionUsbUnavailable))
    }
    refreshSystemPapers()
  }

  var canScan: Bool {
    guard !isScanning else { return false }
    guard availableBackends.contains(backend) else { return false }
    if backend == .mock { return true }
    return connectionState.isConnected && realConfigurationValidationMessage == nil
  }

  var scanActionTitle: String {
    backend == .mock ? String(localized: .scanActionPreview) : String(localized: .scanActionStart)
  }

  var outputDimensionSummary: String {
    configuration.dimensionSummary(for: backend)
  }

  var firmwareLocation: String? {
    firmwareAccess.url?.path
  }

  var rawCaptureDimensionsSummary: String {
    configuration.rawCaptureDimensionsSummary(for: backend)
  }

  var rawCaptureSizeSummary: String {
    configuration.formattedRawCaptureBytes(for: backend)
  }

  var displayedPixelSummary: String {
    guard let result = currentResult else { return "" }
    return previewShowsOriginal ? result.rawPixelSummary : result.pixelSummary
  }

  var usesReducedSample: Bool {
    configuration.usesReducedSample(for: backend)
  }

  var realConfigurationValidationMessage: String? {
    guard backend == .device else { return nil }
    return configuration.realValidationMessage()
  }

  var recipeValidationMessage: String? {
    if let result = currentResult {
      return recipe.validationMessage(
        for: result.capture.configuration,
        inputWidth: Int(result.capture.width),
        inputHeight: Int(result.capture.height)
      )
    }
    return recipe.validationMessage(
      for: configuration,
      inputWidth: configuration.pixelWidth(for: backend),
      inputHeight: configuration.pixelHeight(for: backend)
    )
  }

  var backendTitle: String {
    switch backend {
    case .device: String(localized: .backendUsb)
    case .mock: String(localized: .backendMockDemo)
    }
  }

  var backendDiagnosticsTitle: String {
    switch backend {
    case .device: String(localized: .backendDiagnosticsUsb)
    case .mock: String(localized: .backendDiagnosticsMock)
    }
  }

  var connectionStatusText: String {
    if backend == .mock { return String(localized: .backendMockDemo) }
    switch connectionState {
    case .mock: return String(localized: .backendMockDemo)
    case .searching: return String(localized: .connectionChecking)
    case .disconnected: return String(localized: .connectionNotConnected)
    case .connected: return String(localized: .connectionConnected)
    case .unavailable: return String(localized: .connectionUsbUnavailable)
    }
  }

  var connectionDetailText: String {
    if backend == .mock {
      return String(localized: .connectionMockDetail)
    }
    switch connectionState {
    case .mock: return String(localized: .connectionMockDetail)
    case .searching: return String(localized: .connectionCheckingDetail)
    case .disconnected: return String(localized: .connectionConnectPrompt)
    case .connected(let device):
      let identifier = String(
        format: "%04X:%04X",
        Int(device.vendorID),
        Int(device.productID)
      )
      return String(
        localized: .connectionUsbLocation(
          identifier, UInt32(device.busNumber), UInt32(device.address)))
    case .unavailable(let message): return message
    }
  }

  var connectionDiagnosticText: String {
    if backend == .device, case .connected(let device) = connectionState {
      let serial = device.serial.isEmpty ? "—" : device.serial
      return String(
        localized: .connectionDiagnostic(
          device.displayName, UInt32(device.busNumber), UInt32(device.address), serial))
    }
    return connectionDetailText
  }

  var emptyScanDescription: String {
    if backend == .mock {
      return String(localized: .scanEmptyMockDescription)
    }
    switch connectionState {
    case .connected:
      return String(localized: .scanEmptyConnected)
    case .searching:
      return String(localized: .connectionCheckingDetail)
    case .disconnected:
      return String(localized: .scanEmptyDisconnected)
    case .unavailable(let message):
      return String(localized: .scanEmptyUsbUnavailable(message))
    case .mock:
      return String(localized: .scanEmptyMock)
    }
  }

  var progressStatusText: String {
    guard progress > 0 else { return statusMessage }
    let percent = progress.formatted(.percent.precision(.fractionLength(0)))
    return String(localized: .scanProgressStatus(percent))
  }

  var builtInPapers: [PaperSpec] { PaperSpec.builtIns }

  var activeColorMode: ScanColorMode {
    currentResult?.capture.configuration.colorMode ?? configuration.colorMode
  }

  var activeOutputSummary: String {
    if let result = currentResult {
      return result.recipe.outputSummary(for: result.capture.configuration)
    }
    return recipe.outputSummary(for: configuration)
  }

  var hasShadingForCurrentCapture: Bool {
    currentResult?.capture.shading != nil
  }

  var historySelection: UUID? {
    get { selectedHistoryID }
    set {
      selectedHistoryID = newValue
      guard let newValue, let result = history.first(where: { $0.id == newValue }) else {
        return
      }
      currentResult = result
      setRecipeWithoutRender(result.recipe)
      lastProcessingBackend = result.processingBackend
      isCropEditing = false
      previewShowsOriginal = false
    }
  }

  var displayedHistoryResult: ScanResult? {
    guard let result = currentResult, history.contains(where: { $0.id == result.id }) else {
      return nil
    }
    return result
  }

  var previewResultForToolbar: ScanResult? {
    switch selectedSection {
    case .scan:
      return currentResult
    case .history:
      return displayedHistoryResult
    case .presets, .diagnostics:
      return nil
    }
  }

  func setBackend(_ newBackend: ScanBackend) {
    guard !isScanning, backend != newBackend, availableBackends.contains(newBackend) else { return }
    backend = newBackend
    statusMessage = String(localized: .commonReady)
    if newBackend == .mock {
      activeDeviceRefreshID = UUID()
      isRefreshingDevices = false
      connectionState = .mock
    } else {
      connectionState = .searching
      refreshDevices()
    }
  }

  func setProcessingBackend(_ newBackend: ImageProcessingBackend) {
    guard !isScanning, processingBackend != newBackend else { return }
    processingBackend = newBackend
    guard let result = currentResult else { return }
    scheduleRender(for: result.capture, recipe: recipe, delay: 0)
  }

  func refreshDevices() {
    guard backend == .device,
      availableBackends.contains(.device),
      !isScanning,
      !isRefreshingDevices
    else { return }
    isRefreshingDevices = true
    let requestID = UUID()
    activeDeviceRefreshID = requestID
    DispatchQueue.global(qos: .userInitiated).async { [weak self] in
      let result = ScannerCoreService.shared.enumerateV30SeDevices()
      DispatchQueue.main.async { [weak self] in
        guard let self, self.activeDeviceRefreshID == requestID else { return }
        self.isRefreshingDevices = false
        guard self.backend == .device else {
          self.connectionState = .mock
          return
        }
        switch result {
        case .success(let devices):
          self.usbDevices = devices
          if let device = devices.first {
            self.connectionState = .connected(device)
          } else {
            self.connectionState = .disconnected
          }
        case .failure(let error):
          self.usbDevices = []
          self.connectionState = .unavailable(error.localizedDescription)
        }
      }
    }
  }

  func refreshDevicesIfNeeded() {
    guard backend == .device,
      availableBackends.contains(.device),
      !isScanning,
      !isRefreshingDevices
    else { return }
    refreshDevices()
  }

  func refreshSystemPapers() {
    DispatchQueue.global(qos: .utility).async { [weak self] in
      let papers = SystemPaperProvider.load()
      DispatchQueue.main.async { [weak self] in
        self?.systemPapers = papers
      }
    }
  }

  func chooseFirmware() {
    guard !isScanning else { return }
    guard let url = firmwareAccess.chooseFromPanel() else { return }
    firmwareAccess.store(url)
    firmwareName = url.lastPathComponent
    firmwareSHA256 = nil
    validateFirmware(at: url)
  }

  func clearFirmware() {
    guard !isScanning else { return }
    firmwareAccess.clear()
    firmwareName = nil
    firmwareSHA256 = nil
    firmwareValidation = .none
  }

  func apply(_ preset: ScanPreset) {
    guard !isScanning else { return }
    configuration = preset.configuration
    recipe = preset.recipe
    selectedSection = .scan
    statusMessage = String(localized: .commonReady)
  }

  func apply(_ preset: UserPreset) {
    guard !isScanning else { return }
    configuration = preset.configuration
    recipe = preset.recipe
    selectedSection = .scan
    statusMessage = String(localized: .commonReady)
  }

  func saveUserPreset(named rawName: String) {
    let name = rawName.trimmingCharacters(in: .whitespacesAndNewlines)
    guard !name.isEmpty else {
      alert = AppAlert(
        title: String(localized: .presetSave), message: String(localized: .presetNameRequired))
      return
    }
    let preset = UserPreset(
      id: UUID(),
      name: name,
      configuration: configuration,
      recipe: recipe,
      createdAt: Date()
    )
    userPresets.insert(preset, at: 0)
    AppPersistence.saveUserPresets(userPresets)
    statusMessage = String(localized: .presetSaved(name))
  }

  func deleteUserPreset(_ preset: UserPreset) {
    userPresets.removeAll { $0.id == preset.id }
    AppPersistence.saveUserPresets(userPresets)
  }

  @discardableResult
  func addCustomPaper(name rawName: String, widthMillimeters: Double, heightMillimeters: Double)
    -> Bool
  {
    let name = rawName.trimmingCharacters(in: .whitespacesAndNewlines)
    guard !name.isEmpty else {
      alert = AppAlert(
        title: String(localized: .paperCustomAdd), message: String(localized: .paperNameRequired))
      return false
    }
    let paper = PaperSpec(
      id: "custom." + UUID().uuidString.lowercased(),
      name: name,
      widthInches: widthMillimeters / 25.4,
      heightInches: heightMillimeters / 25.4,
      source: .custom
    )
    if let message = paper.validationMessage {
      alert = AppAlert(title: String(localized: .paperValidationTitle), message: message)
      return false
    }
    let previous = customPapers
    customPapers.append(paper)
    do {
      try PaperStore.saveCustomPapers(customPapers)
      statusMessage = String(localized: .paperCustomSaved(paper.displayTitle))
      return true
    } catch {
      customPapers = previous
      alert = AppAlert(
        title: String(localized: .paperCustomSaveFailed), message: error.localizedDescription)
      return false
    }
  }

  func deleteCustomPaper(_ paper: PaperSpec) {
    let previous = customPapers
    customPapers.removeAll { $0.id == paper.id }
    do {
      try PaperStore.saveCustomPapers(customPapers)
    } catch {
      customPapers = previous
      alert = AppAlert(
        title: String(localized: .paperCustomSaveFailed), message: error.localizedDescription)
      return
    }
    if configuration.paper.id == paper.id {
      configuration.paper = ScannerDefaults.scan.paper
    }
    if recipe.targetPaper.id == paper.id {
      recipe.targetPaper = ScannerDefaults.recipe.targetPaper
    }
  }

  func prepareNewScan() {
    guard !isScanning else { return }
    currentResult = nil
    lastProcessingBackend = nil
    selectedHistoryID = nil
    selectedSection = .scan
    progress = 0
    rowsReceived = 0
    totalRows = UInt32(configuration.pixelHeight(for: backend))
    statusMessage = String(localized: .commonReady)
    isCropEditing = false
    previewShowsOriginal = false
  }

  func toggleCropEditing() {
    guard currentResult != nil else { return }
    if isCropEditing {
      previewShowsOriginal = previewShowsOriginalBeforeCrop
      isCropEditing = false
    } else {
      previewShowsOriginalBeforeCrop = previewShowsOriginal
      previewShowsOriginal = true
      isCropEditing = true
    }
  }

  func resetOutputSettings() {
    guard !isScanning else { return }
    configuration.colorMode = ScannerDefaults.scan.colorMode
    if var result = currentResult {
      result.capture.configuration.colorMode = ScannerDefaults.scan.colorMode
      replaceCurrentResult(result)
    }
    var updated = recipe
    updated.resetOutput()
    recipe = updated
  }

  func setOutputColorMode(_ mode: ScanColorMode) {
    guard !isScanning else { return }
    configuration.colorMode = mode
    guard var result = currentResult else { return }
    result.capture.configuration.colorMode = mode
    replaceCurrentResult(result)
    scheduleRender(for: result.capture, recipe: recipe, delay: 0.05)
  }

  func startPreviewScan() {
    guard !isScanning else {
      alert = AppAlert(
        title: String(localized: .commonScan),
        message: String(localized: .scanAlreadyInProgress)
      )
      return
    }

    if backend == .device {
      guard connectionState.isConnected else {
        alert = AppAlert(
          title: String(localized: .scanNotConnectedTitle),
          message: connectionDetailText
        )
        return
      }
      if let validation = realConfigurationValidationMessage {
        alert = AppAlert(
          title: String(localized: .scanSettings),
          message: validation
        )
        return
      }
    }

    let snapshot = configuration
    let backendSnapshot = backend
    let width = snapshot.pixelWidth(for: backendSnapshot)
    let height = snapshot.pixelHeight(for: backendSnapshot)
    if recipe.outputTarget == .customPixels, recipe.customWidth <= 0 || recipe.customHeight <= 0 {
      var updatedRecipe = recipe
      updatedRecipe.customWidth = width
      updatedRecipe.customHeight = height
      setRecipeWithoutRender(updatedRecipe)
      schedulePersist()
    }
    let scanID = UUID()
    activeScanID = scanID
    isScanning = true
    progress = 0
    rowsReceived = 0
    totalRows = UInt32(height)
    statusMessage = String(localized: .scanPreparing)
    isCropEditing = false
    previewShowsOriginal = false

    let operation = ScannerCoreService.shared.scan(
      configuration: snapshot,
      pixelWidth: width,
      pixelHeight: height,
      backend: backendSnapshot,
      firmwarePath: backendSnapshot == .device ? firmwareAccess.path : nil,
      progress: { [weak self] fraction, rows, total in
        DispatchQueue.main.async { [weak self] in
          guard let self, self.activeScanID == scanID else { return }
          self.progress = min(max(fraction, 0), 1)
          self.rowsReceived = rows
          self.totalRows = total
          if self.progress > 0 {
            self.statusMessage = String(localized: .scanProgress)
          }
        }
      },
      completion: { [weak self] result in
        DispatchQueue.main.async { [weak self] in
          guard let self, self.activeScanID == scanID else { return }
          self.activeOperation = nil
          self.isScanning = false
          switch result {
          case .success(let rawScan):
            let buffer = rawScan.buffer
            let capture = ScanCapture(
              id: UUID(),
              createdAt: Date(),
              configuration: snapshot,
              backend: backendSnapshot,
              usedReducedSample: snapshot.usesReducedSample(for: backendSnapshot),
              width: buffer.width,
              height: buffer.height,
              bitDepth: buffer.bitDepth,
              channels: buffer.channels,
              rowStride: buffer.rowStride,
              pixelFormat: buffer.pixelFormat,
              rawPixels: buffer.pixels,
              rawImage: buffer.cgImage,
              rawThumbnail: buffer.thumbnail,
              shading: rawScan.shading
            )
            let result = ScanResult(
              capture: capture,
              recipe: self.recipe,
              processedImage: buffer.cgImage,
              processedThumbnail: buffer.thumbnail,
              width: buffer.width,
              height: buffer.height,
              bitDepth: buffer.bitDepth,
              channels: buffer.channels,
              rowStride: buffer.rowStride,
              pixelFormat: buffer.pixelFormat
            )
            self.currentResult = result
            self.lastProcessingBackend = nil
            self.selectedHistoryID = result.id
            if self.rememberHistory {
              self.history.insert(result, at: 0)
              self.trimHistory()
            }
            self.progress = 1
            self.rowsReceived = buffer.height
            self.totalRows = buffer.height
            self.statusMessage = String(localized: .scanProcessing)
            self.scheduleRender(for: capture, recipe: self.recipe, delay: 0)
          case .failure(let error):
            if let coreError = error as? ScannerCoreError,
              case .cancelled = coreError
            {
              self.statusMessage = String(localized: .scanCanceled)
            } else {
              self.statusMessage = error.localizedDescription
              self.alert = AppAlert(
                title: String(localized: .scanFailed),
                message: error.localizedDescription
              )
            }
            if backendSnapshot == .device {
              self.refreshDevices()
            }
          }
        }
      }
    )
    activeOperation = operation
  }

  func cancelScan() {
    guard isScanning else { return }
    statusMessage = String(localized: .scanCanceling)
    activeOperation?.cancel()
  }

  func exportCurrentScan() {
    guard let result = currentResult else { return }
    guard !isRendering else {
      alert = AppAlert(
        title: String(localized: .exportWaitTitle), message: String(localized: .exportWaitMessage))
      return
    }
    guard let pngData = result.pngData() else {
      alert = AppAlert(
        title: String(localized: .exportFailed),
        message: String(localized: .errorPngData)
      )
      return
    }
    savePNG(
      pngData,
      suggestedName: result.exportFileName,
      title: String(localized: .exportSaveTitle)
    )
  }

  func exportRawScan() {
    guard let result = currentResult else { return }
    guard let pngData = result.rawPNGData() else {
      alert = AppAlert(
        title: String(localized: .exportFailed),
        message: String(localized: .errorPngData)
      )
      return
    }
    savePNG(
      pngData,
      suggestedName: result.rawExportFileName,
      title: String(localized: .exportRawTitle)
    )
  }

  private func savePNG(_ data: Data, suggestedName: String, title: String) {
    let panel = NSSavePanel()
    panel.allowedContentTypes = [.png]
    panel.canCreateDirectories = true
    panel.nameFieldStringValue = suggestedName
    panel.title = title
    guard panel.runModal() == .OK, let url = panel.url else { return }
    do {
      try data.write(to: url, options: .atomic)
      statusMessage = String(localized: .exportComplete)
    } catch {
      alert = AppAlert(
        title: String(localized: .exportFailed),
        message: error.localizedDescription
      )
    }
  }

  private func trimHistory() {
    if history.count > Self.maxHistoryCount {
      history.removeLast(history.count - Self.maxHistoryCount)
    }
    var totalBytes = history.reduce(0) { $0 + $1.byteCount }
    while history.count > 1 && totalBytes > Self.maxHistoryBytes {
      totalBytes -= history.removeLast().byteCount
    }
    if let selectedHistoryID, !history.contains(where: { $0.id == selectedHistoryID }),
      let first = history.first
    {
      self.selectedHistoryID = first.id
      currentResult = first
      setRecipeWithoutRender(first.recipe)
    }
  }

  func clearHistory() {
    history.removeAll()
    selectedHistoryID = nil
  }

  func deleteHistory(_ result: ScanResult) {
    history.removeAll { $0.id == result.id }
    if selectedHistoryID == result.id {
      let nextSelection = history.first
      selectedHistoryID = nextSelection?.id
      currentResult = nextSelection
      if let nextSelection {
        setRecipeWithoutRender(nextSelection.recipe)
      }
    }
  }

  func persistNow() {
    pendingPersistWork?.cancel()
    pendingPersistWork = nil
    AppPersistence.saveSettings(
      PersistedSettings(
        configuration: configuration,
        recipe: recipe,
        backend: backend,
        processingBackend: processingBackend,
        rememberHistory: rememberHistory
      ))
  }

  func copyDiagnostics() {
    let backendText =
      backend == .device
      ? "V30 SE USB / libusb (backend_kind = 1)"
      : "Mock C ABI (backend_kind = 0)"
    let backendStatusLines = backendStatuses.map { status in
      let flags = [
        status.compiled ? "compiled" : "not compiled",
        status.installed ? "installed" : "not installed",
        status.available ? "available" : "unavailable",
      ].joined(separator: ", ")
      return "Transport backend \(status.backend.rawValue): \(flags)"
    }
    let lines =
      [
        "V30 Scan",
        "Backend: \(backendText)",
        "Available transport backends: \(availableBackends.map(\.rawValue).joined(separator: ", "))",
      ] + backendStatusLines + [
        "Connection: \(connectionStatusText)",
        "Connection detail: \(connectionDiagnosticText)",
        "Device: \(deviceInfo.name)",
        String(format: "VID:PID: %04X:%04X", Int(deviceInfo.vendorID), Int(deviceInfo.productID)),
        String(format: "Model ID: 0x%04X", Int(deviceInfo.modelID)),
        "Firmware file: \(firmwareName ?? "not selected")",
        "Selected firmware SHA-256: \(firmwareSHA256 ?? "not computed")",
        "Expected firmware SHA-256: \(deviceInfo.firmwareSHA256)",
        "Scan configuration: \(configuration.summary)",
        "Output recipe: \(recipe.shortDescription)",
        "Processing backend setting: \(processingBackend.rawValue)",
        "Last processing backend: \(lastProcessingBackend?.rawValue ?? "not run")",
        "Metal processing available: \(metalProcessingAvailable ? "yes" : "no")",
        "Raw capture limit: \(ScanConfiguration.maxRawCaptureBytes / (1024 * 1024)) MiB",
        "Core build: CMake + vcpkg (macOS app presets)",
      ]
    NSPasteboard.general.clearContents()
    NSPasteboard.general.setString(lines.joined(separator: "\n"), forType: .string)
  }

  private func bindPersistence() {
    $configuration.dropFirst().sink { [weak self] _ in
      self?.schedulePersist()
    }.store(in: &cancellables)
    $recipe.dropFirst().sink { [weak self] newRecipe in
      self?.recipeDidChange(newRecipe)
    }.store(in: &cancellables)
    $backend.dropFirst().sink { [weak self] _ in
      self?.schedulePersist()
    }.store(in: &cancellables)
    $processingBackend.dropFirst().sink { [weak self] _ in
      self?.schedulePersist()
    }.store(in: &cancellables)
    $rememberHistory.dropFirst().sink { [weak self] _ in
      self?.schedulePersist()
    }.store(in: &cancellables)
  }

  private func schedulePersist() {
    pendingPersistWork?.cancel()
    let work = DispatchWorkItem { [weak self] in
      self?.persistNow()
    }
    pendingPersistWork = work
    DispatchQueue.main.asyncAfter(deadline: .now() + 0.25, execute: work)
  }

  private func setRecipeWithoutRender(_ newRecipe: EditRecipe) {
    suppressRecipeChange = true
    recipe = newRecipe
    suppressRecipeChange = false
  }

  private func recipeDidChange(_ newRecipe: EditRecipe) {
    if suppressRecipeChange { return }
    var effective = newRecipe
    if effective.outputTarget == .customPixels,
      effective.customWidth <= 0 || effective.customHeight <= 0
    {
      let dimensionSource = currentResult?.capture
      effective.customWidth =
        dimensionSource.map { Int($0.width) } ?? configuration.pixelWidth(for: backend)
      effective.customHeight =
        dimensionSource.map { Int($0.height) } ?? configuration.pixelHeight(for: backend)
      suppressRecipeChange = true
      recipe = effective
      suppressRecipeChange = false
    }
    guard var result = currentResult else {
      schedulePersist()
      return
    }
    result.recipe = effective
    replaceCurrentResult(result)
    scheduleRender(for: result.capture, recipe: effective, delay: 0.12)
    schedulePersist()
  }

  private func replaceCurrentResult(_ result: ScanResult) {
    currentResult = result
    if let index = history.firstIndex(where: { $0.id == result.id }) {
      history[index] = result
    }
  }

  private func scheduleRender(for capture: ScanCapture, recipe: EditRecipe, delay: TimeInterval) {
    let token = UUID()
    renderGeneration = token
    pendingRenderWork?.cancel()
    isRendering = true
    statusMessage = String(localized: .scanProcessing)
    let work = DispatchWorkItem { [weak self] in
      guard let self, self.renderGeneration == token else { return }
      self.renderNow(capture: capture, recipe: recipe, token: token)
    }
    pendingRenderWork = work
    if delay > 0 {
      DispatchQueue.main.asyncAfter(deadline: .now() + delay, execute: work)
    } else {
      DispatchQueue.main.async(execute: work)
    }
  }

  private func renderNow(capture: ScanCapture, recipe: EditRecipe, token: UUID) {
    guard renderGeneration == token else { return }
    if let message = recipe.validationMessage(
      for: capture.configuration,
      inputWidth: Int(capture.width),
      inputHeight: Int(capture.height)
    ) {
      isRendering = false
      statusMessage = message
      return
    }
    _ = ScannerCoreService.shared.render(
      capture: capture,
      recipe: recipe,
      backend: processingBackend
    ) { [weak self] result in
      DispatchQueue.main.async { [weak self] in
        guard let self, self.renderGeneration == token else { return }
        self.isRendering = false
        switch result {
        case .success(let processed):
          let buffer = processed.buffer
          if var current = self.currentResult, current.id == capture.id {
            current.processedImage = buffer.cgImage
            current.processedThumbnail = buffer.thumbnail
            current.width = buffer.width
            current.height = buffer.height
            current.bitDepth = buffer.bitDepth
            current.channels = buffer.channels
            current.rowStride = buffer.rowStride
            current.pixelFormat = buffer.pixelFormat
            current.processingBackend = processed.backendUsed
            current.recipe = recipe
            self.replaceCurrentResult(current)
            self.lastProcessingBackend = processed.backendUsed
            self.trimHistory()
            self.statusMessage = String(localized: .scanComplete)
          }
        case .failure(let error):
          self.statusMessage = error.localizedDescription
          self.alert = AppAlert(
            title: String(localized: .errorPostprocess),
            message: error.localizedDescription
          )
        }
      }
    }
  }

  private func validateFirmware(at url: URL) {
    firmwareValidation = .checking
    let expected = deviceInfo.firmwareSHA256.lowercased()
    DispatchQueue.global(qos: .utility).async { [weak self] in
      let result = FirmwareAccess.sha256Hex(of: url)
      DispatchQueue.main.async { [weak self] in
        guard let self, self.firmwareAccess.url == url else { return }
        switch result {
        case .success(let hash):
          self.firmwareSHA256 = hash
          if expected.isEmpty || hash.lowercased() == expected {
            self.firmwareValidation = .valid(sha256: hash)
          } else {
            self.firmwareValidation = .mismatch(sha256: hash)
          }
        case .failure(let error):
          self.firmwareSHA256 = nil
          self.firmwareValidation = .unreadable(error.localizedDescription)
        }
      }
    }
  }
}
