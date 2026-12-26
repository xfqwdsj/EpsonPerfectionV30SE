import AppKit
import SwiftUI

struct PreviewGlassDetail: Identifiable, Equatable {
  let id: String
  let label: String
  let value: String
  var monospaced = false
}

struct PreviewGlassStatusItem: Identifiable, Equatable {
  let id: String
  let priority: Int
  let title: String
  let compactText: String
  let systemImage: String
  let details: [PreviewGlassDetail]
  let estimatedWidth: CGFloat

  init(
    id: String,
    priority: Int,
    title: String,
    compactText: String,
    systemImage: String,
    details: [PreviewGlassDetail],
    estimatedWidth: CGFloat? = nil
  ) {
    self.id = id
    self.priority = priority
    self.title = title
    self.compactText = compactText
    self.systemImage = systemImage
    self.details = details
    self.estimatedWidth = estimatedWidth ?? PreviewGlassMetrics.width(for: compactText)
  }
}

struct PreviewScanProgress: Equatable {
  let progress: Double
  let rowsReceived: UInt32
  let totalRows: UInt32
  let accessibilityText: String
}

enum PreviewGlassMetrics {
  static let dockReserveHeight: CGFloat = 44
  static let horizontalInset: CGFloat = 14
  static let bottomInset: CGFloat = 8
  static let itemGap: CGFloat = 8
  static let itemHeight: CGFloat = 28
  static let itemFontSize: CGFloat = 11
  static let iconWidth: CGFloat = 16
  static let iconSpacing: CGFloat = 6
  static let horizontalPadding: CGFloat = 10
  static let overflowButtonSize: CGFloat = 28
  static let zoomIconWidth: CGFloat = 24
  static let zoomValueWidth: CGFloat = 60
  static let zoomButtonHeight: CGFloat = 24
  static let zoomInset = (itemHeight - zoomButtonHeight) / 2
  static let zoomBoardWidth = 2 * zoomIconWidth + zoomValueWidth + 2 * zoomInset
  static let processingPillWidth: CGFloat = 112

  private static var textFont: NSFont {
    NSFont.monospacedDigitSystemFont(
      ofSize: itemFontSize,
      weight: .medium
    )
  }

  static func width(for text: String) -> CGFloat {
    let textWidth = (text as NSString).size(withAttributes: [.font: textFont]).width
    return ceil(textWidth) + iconWidth + iconSpacing + horizontalPadding * 2 + 2
  }
}

extension View {
  /// Exposes inline supporting text as an accessibility hint without replacing the control label.
  @ViewBuilder
  func inspectorAccessibilityHint(_ hint: String?) -> some View {
    if let hint {
      accessibilityHint(Text(hint))
    } else {
      self
    }
  }
}

extension View {
  /// Applies the system Liquid Glass material on macOS 26+, with a standard material fallback.
  @ViewBuilder
  fileprivate func v30GlassSurface<S: Shape>(interactive: Bool = false, in shape: S) -> some View {
    if #available(macOS 26.0, *) {
      glassEffect(interactive ? .regular.interactive() : .regular, in: shape)
    } else {
      background(.regularMaterial, in: shape)
    }
  }

  /// Independent effects materialize in place instead of morphing into a neighbor.
  @ViewBuilder
  fileprivate func v30GlassIdentity<ID: Hashable & Sendable>(
    _ id: ID,
    in namespace: Namespace.ID,
    matchesNeighbors: Bool = true
  ) -> some View {
    if #available(macOS 26.0, *) {
      glassEffectID(id, in: namespace)
        .glassEffectTransition(matchesNeighbors ? .matchedGeometry : .materialize)
    } else {
      transition(.scale(scale: 0.96).combined(with: .opacity))
    }
  }
}

private struct V30GlassContainer<Content: View>: View {
  let spacing: CGFloat
  private let content: () -> Content

  init(spacing: CGFloat, @ViewBuilder content: @escaping () -> Content) {
    self.spacing = spacing
    self.content = content
  }

  var body: some View {
    if #available(macOS 26.0, *) {
      GlassEffectContainer(spacing: spacing) {
        content()
      }
    } else {
      content()
    }
  }
}

/// Caption typography used for supporting descriptions in and below form sections.
struct InspectorCaptionText: View {
  let text: String

  init(_ resource: LocalizedStringResource) {
    text = String(localized: resource)
  }

  init(text: String) {
    self.text = text
  }

  var body: some View {
    Text(text)
      .font(.caption)
      .foregroundStyle(.secondary)
      .fixedSize(horizontal: false, vertical: true)
  }
}

/// Label for a form row, optionally carrying an inline supporting description.
struct InspectorRowLabel: View {
  let title: LocalizedStringResource
  var description: String?

  var body: some View {
    if let description {
      VStack(alignment: .leading, spacing: 2) {
        Text(title)
        InspectorCaptionText(text: description)
          .accessibilityHidden(true)
      }
    } else {
      Text(title)
    }
  }
}

/// Read-only row for grouped settings forms: label leading, value trailing.
struct InspectorInfoRow: View {
  let label: LocalizedStringResource
  let value: String
  var monospaced = false
  var selectable = true
  var description: String?

  var body: some View {
    LabeledContent {
      Group {
        if selectable {
          Text(value).textSelection(.enabled)
        } else {
          Text(value)
        }
      }
      .font(monospaced ? .system(.body, design: .monospaced) : .body.monospacedDigit())
      .foregroundStyle(.secondary)
      .multilineTextAlignment(.trailing)
      .fixedSize(horizontal: false, vertical: true)
    } label: {
      InspectorRowLabel(title: label, description: description)
    }
    .inspectorAccessibilityHint(description)
  }
}

/// Row with a leading item label and a trailing small bordered action button.
struct InspectorActionRow: View {
  let label: LocalizedStringResource
  let actionTitle: LocalizedStringResource
  var isDisabled = false
  var description: String?
  let action: () -> Void

  var body: some View {
    LabeledContent {
      Button(actionTitle, action: action)
        .buttonStyle(.bordered)
        .controlSize(.small)
        .disabled(isDisabled)
        .inspectorAccessibilityHint(description)
    } label: {
      InspectorRowLabel(title: label, description: description)
    }
  }
}

/// Row that pairs a leading label with the standard macOS picker control.
struct InspectorPickerRow<Value: Hashable, Content: View>: View {
  enum Style {
    case menu
    case segmented
  }

  let label: LocalizedStringResource
  @Binding var selection: Value
  let style: Style
  let description: String?
  private let content: () -> Content

  init(
    _ label: LocalizedStringResource,
    selection: Binding<Value>,
    style: Style = .menu,
    description: String? = nil,
    @ViewBuilder content: @escaping () -> Content
  ) {
    self.label = label
    self._selection = selection
    self.style = style
    self.description = description
    self.content = content
  }

  var body: some View {
    LabeledContent {
      Group {
        switch style {
        case .menu:
          Picker("", selection: $selection) {
            content()
          }
          .labelsHidden()
          .pickerStyle(.menu)
          .inspectorAccessibilityHint(description)
        case .segmented:
          Picker("", selection: $selection) {
            content()
          }
          .labelsHidden()
          .pickerStyle(.segmented)
          .fixedSize()
          .inspectorAccessibilityHint(description)
        }
      }
    } label: {
      InspectorRowLabel(title: label, description: description)
    }
  }
}

/// Row for continuous parameters: label and formatted value above the slider.
struct InspectorSliderRow: View {
  let title: LocalizedStringResource
  @Binding var value: Double
  let range: ClosedRange<Double>
  var fractionDigits: Int = 2
  var description: String?

  private var formattedValue: String {
    value.formatted(.number.precision(.fractionLength(fractionDigits)))
  }

  var body: some View {
    VStack(alignment: .leading, spacing: 6) {
      HStack(alignment: .firstTextBaseline, spacing: 12) {
        Text(title)
        Spacer(minLength: 0)
        Text(formattedValue)
          .font(.body.monospacedDigit())
          .foregroundStyle(.secondary)
      }
      if let description {
        InspectorCaptionText(text: description)
      }
      Slider(value: $value, in: range)
    }
    .accessibilityElement(children: .combine)
    .accessibilityLabel(title)
    .accessibilityValue(formattedValue)
    .inspectorAccessibilityHint(description)
  }
}

/// Native toggle row with an optional inline explanation in its label.
struct InspectorToggleRow: View {
  let title: LocalizedStringResource
  @Binding var isOn: Bool
  var description: String?

  var body: some View {
    Toggle(isOn: $isOn) {
      InspectorRowLabel(title: title, description: description)
    }
    .inspectorAccessibilityHint(description)
  }
}

/// Native integer stepper row with an optional inline explanation in its label.
struct InspectorStepperRow: View {
  let title: LocalizedStringResource
  @Binding var value: Int
  let range: ClosedRange<Int>
  var description: String?

  var body: some View {
    Stepper(value: $value, in: range) {
      HStack(spacing: 12) {
        InspectorRowLabel(title: title, description: description)
        Spacer(minLength: 0)
        Text(value, format: .number)
          .font(.body.monospacedDigit())
          .foregroundStyle(.secondary)
          .accessibilityHidden(true)
      }
    }
    .accessibilityLabel(Text(title))
    .accessibilityValue(Text(value, format: .number))
    .inspectorAccessibilityHint(description)
  }
}

/// Trailing-aligned status value with a small system color indicator.
struct InspectorStatusValue: View {
  let text: String
  let tint: Color

  var body: some View {
    HStack(spacing: 6) {
      Circle()
        .fill(tint)
        .frame(width: 7, height: 7)
        .accessibilityHidden(true)
      Text(text)
        .foregroundStyle(.secondary)
        .multilineTextAlignment(.trailing)
    }
  }
}

func connectionStatusTint(backend: ScanBackend, state: ScannerConnectionState) -> Color {
  switch backend {
  case .mock:
    return .orange
  case .device:
    switch state {
    case .connected:
      return .green
    case .unavailable:
      return .red
    default:
      return .orange
    }
  }
}

/// Caption-style explanatory text used in grouped form section footers.
struct InspectorFooterText: View {
  let text: String

  init(_ resource: LocalizedStringResource) {
    text = String(localized: resource)
  }

  init(text: String) {
    self.text = text
  }

  var body: some View {
    InspectorCaptionText(text: text)
  }
}

/// Row of secondary actions aligned to the trailing edge of a form.
struct InspectorActionButtonsRow<Content: View>: View {
  private let content: () -> Content

  init(@ViewBuilder content: @escaping () -> Content) {
    self.content = content
  }

  var body: some View {
    HStack(spacing: 8) {
      Spacer(minLength: 0)
      content()
    }
  }
}

/// Builds the compact status items shared by the scan and history preview overlays.
func makePreviewGlassStatusItems(
  for result: ScanResult,
  showsOriginal: Bool
) -> [PreviewGlassStatusItem] {
  let configuration = result.configuration
  let colorMode = configuration.colorMode
  let backendTitle =
    result.backend == .mock
    ? String(localized: .backendMockDemo) : String(localized: .sourceUsbScan)
  let backendSymbol = result.backend == .mock ? "sparkles" : "cable.connector"
  let displayedSummary = showsOriginal ? result.rawPixelSummary : result.pixelSummary
  let displayedTitle =
    showsOriginal ? String(localized: .previewRaw) : String(localized: .previewProcessed)
  let displayedSymbol = showsOriginal ? "camera.aperture" : "photo"
  let rawDimensions = String(
    localized: .scanDimension(
      Int32(result.capture.width),
      Int32(result.capture.height)
    ))
  let outputDimensions = String(
    localized: .scanDimension(
      Int32(result.width),
      Int32(result.height)
    ))
  let rawBytes = previewFormattedByteCount(result.capture.rawByteCount)
  let dpiText = String(localized: .scanDpiValue(Int32(configuration.dpi)))
  let outputSummary = result.recipe.outputSummary(for: configuration)
  let paperTitle = configuration.paper.displayTitle

  var captureDetails = [
    PreviewGlassDetail(
      id: "source",
      label: String(localized: .previewImageSource),
      value: displayedTitle
    ),
    PreviewGlassDetail(
      id: "size",
      label: String(localized: .previewDetailsSize),
      value: displayedSummary,
      monospaced: true
    ),
    PreviewGlassDetail(
      id: "rawDimensions",
      label: String(localized: .scanRawCaptureDimensions),
      value: rawDimensions,
      monospaced: true
    ),
    PreviewGlassDetail(
      id: "rawSize",
      label: String(localized: .scanRawCaptureSize),
      value: rawBytes,
      monospaced: true
    ),
  ]
  if result.usedReducedSample {
    captureDetails.append(
      PreviewGlassDetail(
        id: "sample",
        label: String(localized: .scanDemoSampleArea),
        value: String(localized: .scanDemoSampleDescription)
      )
    )
  }

  // Keep the capture chip width stable when switching between raw and processed previews.
  let captureItem = PreviewGlassStatusItem(
    id: "capture",
    priority: 100,
    title: String(localized: .previewDetailsCapture),
    compactText: displayedSummary,
    systemImage: displayedSymbol,
    details: captureDetails,
    estimatedWidth: max(
      PreviewGlassMetrics.width(for: result.rawPixelSummary),
      PreviewGlassMetrics.width(for: result.pixelSummary)
    )
  )
  let configurationItem = PreviewGlassStatusItem(
    id: "configuration",
    priority: 90,
    title: String(localized: .previewDetailsConfiguration),
    compactText: dpiText,
    systemImage: "ruler",
    details: [
      PreviewGlassDetail(
        id: "dpi",
        label: String(localized: .scanResolution),
        value: dpiText,
        monospaced: true
      ),
      PreviewGlassDetail(
        id: "colorMode",
        label: String(localized: .scanColorMode),
        value: colorMode.title
      ),
      PreviewGlassDetail(
        id: "bitDepth",
        label: String(localized: .scanBitDepth),
        value: configuration.bitDepth.title
      ),
      PreviewGlassDetail(
        id: "paper",
        label: String(localized: .scanPaper),
        value: paperTitle
      ),
    ]
  )
  let colorItem = PreviewGlassStatusItem(
    id: "color",
    priority: 80,
    title: String(localized: .previewDetailsColor),
    compactText: colorMode.title,
    systemImage: colorMode.systemImage,
    details: [
      PreviewGlassDetail(
        id: "colorMode",
        label: String(localized: .scanColorMode),
        value: colorMode.title
      ),
      PreviewGlassDetail(
        id: "mode",
        label: String(localized: .postprocessMode),
        value: result.recipe.shortDescription
      ),
    ]
  )
  let sourceItem = PreviewGlassStatusItem(
    id: "source",
    priority: 70,
    title: String(localized: .previewDetailsSource),
    compactText: backendTitle,
    systemImage: backendSymbol,
    details: [
      PreviewGlassDetail(
        id: "backend",
        label: String(localized: .commonBackend),
        value: backendTitle
      ),
      PreviewGlassDetail(
        id: "imageSource",
        label: String(localized: .previewImageSource),
        value: displayedTitle
      ),
      PreviewGlassDetail(
        id: "paper",
        label: String(localized: .scanPaper),
        value: paperTitle
      ),
    ]
  )
  let outputItem = PreviewGlassStatusItem(
    id: "output",
    priority: 60,
    title: String(localized: .previewDetailsOutput),
    compactText: outputSummary,
    systemImage: "crop",
    details: [
      PreviewGlassDetail(
        id: "target",
        label: String(localized: .postprocessOutputSize),
        value: result.recipe.outputTarget.title
      ),
      PreviewGlassDetail(
        id: "scale",
        label: String(localized: .postprocessScaleMode),
        value: result.recipe.scaleMode.title
      ),
      PreviewGlassDetail(
        id: "summary",
        label: String(localized: .postprocessOutputSummary),
        value: outputSummary
      ),
      PreviewGlassDetail(
        id: "pixels",
        label: String(localized: .postprocessOutputSize),
        value: outputDimensions,
        monospaced: true
      ),
    ]
  )

  return [captureItem, configurationItem, colorItem, sourceItem, outputItem]
    .sorted { $0.priority > $1.priority }
}

private func previewFormattedByteCount(_ bytes: Int) -> String {
  Int64(bytes).formatted(.byteCount(style: .file))
}

struct PreviewFloatingControls: View {
  let items: [PreviewGlassStatusItem]
  @Binding var zoom: CGFloat
  let zoomEnabled: Bool
  let showsZoom: Bool
  let scanning: PreviewScanProgress?
  let isRendering: Bool

  @State private var isOverflowExpanded = false
  @Environment(\.accessibilityReduceMotion) private var reduceMotion
  @State private var revealedCount = 0
  @State private var dockWidth: CGFloat = 0
  @State private var resultReady = false
  @State private var expandedDetailID: String?
  @Namespace private var namespace

  private enum Phase {
    case placeholder, scanning, result
  }

  private var phase: Phase {
    if scanning != nil { return .scanning }
    return items.isEmpty ? .placeholder : .result
  }

  private var orderedItems: [PreviewGlassStatusItem] {
    items.sorted { $0.priority > $1.priority }
  }

  var body: some View {
    Color.clear
      .frame(maxWidth: .infinity)
      .frame(height: PreviewGlassMetrics.itemHeight)
      .onGeometryChange(for: CGFloat.self) {
        $0.size.width
      } action: { width in
        // Ignore transient proposals that cannot even fit the two controls.
        let minimum =
          PreviewGlassMetrics.zoomBoardWidth + PreviewGlassMetrics.itemGap
          + PreviewGlassMetrics.overflowButtonSize
        if width >= minimum { dockWidth = width }
      }
      .overlay(alignment: .bottomLeading) {
        if dockWidth > 0 { dock(makeLayout(totalWidth: dockWidth)) }
      }
  }

  private func dock(_ layout: PreviewFloatingLayout) -> some View {
    let zoomVisible = showsZoom && scanning == nil
    return HStack(alignment: .bottom, spacing: 0) {
      statusArea(layout)
        .frame(maxWidth: layout.statusAreaWidth, alignment: .bottomLeading)
      Spacer(minLength: 0)
      if zoomVisible && !layout.isOverflowExpanded && revealedCount == 0 {
        PreviewZoomControls(
          zoom: $zoom,
          isEnabled: zoomEnabled
        )
        .frame(height: PreviewGlassMetrics.itemHeight)
        .opacity(zoomVisible ? 1 : 0)
        .allowsHitTesting(zoomVisible)
        .disabled(!zoomVisible)
        .accessibilityHidden(!zoomVisible)
        .transition(.move(edge: .trailing).combined(with: .opacity))
      }
    }
    .frame(width: dockWidth, height: PreviewGlassMetrics.itemHeight, alignment: .bottom)
    .animation(reduceMotion ? nil : .snappy(duration: 0.22), value: isRendering)
    .task(id: layout.revealTarget) {
      await revealOverflow(to: layout.revealTarget)
    }
    .onChange(of: layout.hasOverflow) { _, hasOverflow in
      if !hasOverflow { isOverflowExpanded = false }
    }
    .onChange(of: items.map(\.id)) { _, _ in
      resetControls()
    }
    .onChange(of: scanning != nil) { _, _ in
      resetControls()
    }
  }

  private func makeLayout(totalWidth: CGFloat) -> PreviewFloatingLayout {
    let items = orderedItems
    let showsZoomControls = showsZoom && scanning == nil
    let collapsedStatusAreaWidth = max(
      0,
      totalWidth
        - (showsZoomControls
          ? PreviewGlassMetrics.zoomBoardWidth + PreviewGlassMetrics.itemGap
          : 0)
    )
    let leadingReserve =
      isRendering && scanning == nil
      ? PreviewGlassMetrics.processingPillWidth + PreviewGlassMetrics.itemGap
      : 0
    let basePrefixCount = visiblePrefixCount(
      items: items,
      availableWidth: max(0, collapsedStatusAreaWidth - leadingReserve)
    )
    let hasOverflow = basePrefixCount < items.count
    let expanded = isOverflowExpanded && hasOverflow && scanning == nil
    let statusAreaWidth = expanded ? totalWidth : collapsedStatusAreaWidth
    let gap = PreviewGlassMetrics.itemGap
    let height = PreviewGlassMetrics.itemHeight
    var placements: [PreviewPlacement] = []
    var right: CGFloat = 0
    var rise: CGFloat = 0

    func append(_ item: PreviewGlassStatusItem?, width: CGFloat) {
      let left = placements.isEmpty ? 0 : right + gap
      let overflowsRow =
        placements.count > basePrefixCount && left + width > totalWidth - leadingReserve
      if rise > 0 || overflowsRow {
        rise += height + gap
      } else {
        right = left + width
      }
      let center = CGPoint(x: max(width, right) - width / 2, y: -rise)
      placements.append(PreviewPlacement(item: item, center: center, width: width))
    }

    for item in items.prefix(basePrefixCount) {
      append(item, width: item.estimatedWidth)
    }
    if hasOverflow {
      append(nil, width: PreviewGlassMetrics.overflowButtonSize)
      // Park folded glass inside the preceding surface, even when the row turns upward.
      let anchorIndex = basePrefixCount + min(revealedCount, items.count - basePrefixCount)
      for (index, item) in items.dropFirst(basePrefixCount).enumerated() {
        if index < revealedCount || expandedDetailID == item.id {
          append(item, width: item.estimatedWidth)
        } else {
          placements.append(
            PreviewPlacement(
              item: item, center: placements[anchorIndex].center,
              width: PreviewGlassMetrics.overflowButtonSize, visible: false
            ))
        }
      }
    } else if !placements.isEmpty {
      // Reuse the disclosure surface for the final item when the entire row fits.
      placements[placements.count - 1].usesDisclosureID = true
    }
    return PreviewFloatingLayout(
      statusAreaWidth: statusAreaWidth,
      itemsAreaWidth: max(0, statusAreaWidth - leadingReserve),
      hasOverflow: hasOverflow,
      isOverflowExpanded: expanded,
      collapsedCount: basePrefixCount,
      revealTarget: expanded ? items.count - basePrefixCount : 0,
      placements: placements
    )
  }

  @ViewBuilder
  private func statusArea(_ layout: PreviewFloatingLayout) -> some View {
    V30GlassContainer(spacing: PreviewGlassMetrics.itemGap) {
      // Keep the glass coordinate space anchored to the dock across scan phases.
      ZStack(alignment: .bottomLeading) {
        if let scanning {
          PreviewScanningGlass(progress: scanning, namespace: namespace)
            .frame(maxWidth: layout.statusAreaWidth, alignment: .leading)
        } else {
          HStack(alignment: .bottom, spacing: PreviewGlassMetrics.itemGap) {
            if isRendering {
              PreviewProcessingGlass(namespace: namespace)
            }
            if !items.isEmpty {
              normalItems(layout)
            }
          }
        }
      }
      .frame(
        width: layout.statusAreaWidth, height: PreviewGlassMetrics.itemHeight,
        alignment: .bottomLeading)
    }
    .animation(reduceMotion ? nil : .smooth(duration: 0.24), value: phase)
  }

  private var labelTransition: AnyTransition {
    guard !reduceMotion else { return .identity }
    return .asymmetric(
      insertion: .opacity.animation(.easeIn(duration: 0.10).delay(0.10)),
      removal: .opacity.animation(.easeOut(duration: 0.08))
    )
  }

  private func normalItems(_ layout: PreviewFloatingLayout) -> some View {
    let panelWidth = min(layout.itemsAreaWidth, 420)
    return ZStack(alignment: .bottomLeading) {
      ForEach(layout.placements) { placement in
        let isPanel = expandedDetailID != nil && placement.item?.id == expandedDetailID
        let glassWidth = isPanel ? panelWidth : placement.width
        let glassLeft =
          isPanel
          ? min(
            max(0, placement.center.x - glassWidth / 2),
            max(0, layout.itemsAreaWidth - glassWidth)
          )
          : placement.center.x - glassWidth / 2

        if resultReady && (expandedDetailID == nil || isPanel) {
          placementGlass(
            placement,
            isPanel: isPanel,
            width: glassWidth,
            buttonOffsetX: placement.center.x - glassLeft - placement.width / 2,
            overflowExpanded: layout.isOverflowExpanded
          )
          .frame(width: glassWidth, alignment: .leading)
          .offset(x: glassLeft, y: placement.center.y)
          .allowsHitTesting(placement.visible || isPanel)
          // Keep accessibilityHidden(false) off this visible control: in the tested
          // SwiftUI/macOS layout it resets the child NSButton's AX frame to the glass
          // bounds instead of preserving the button's own frame.
        }
      }
    }
    .frame(
      width: layout.itemsAreaWidth, height: PreviewGlassMetrics.itemHeight,
      alignment: .bottomLeading
    )
    .animation(reduceMotion ? nil : .snappy(duration: 0.22), value: layout.collapsedCount)
    // Mount the slots before inserting glass so the first frame has a local origin.
    .onGeometryChange(for: Bool.self) {
      $0.size.width > 0
    } action: { ready in
      withAnimation(reduceMotion ? nil : .smooth(duration: 0.24)) {
        resultReady = ready
      }
    }
    .onDisappear { resultReady = false }
  }

  @ViewBuilder
  private func placementGlass(
    _ placement: PreviewPlacement,
    isPanel: Bool,
    width: CGFloat,
    buttonOffsetX: CGFloat,
    overflowExpanded: Bool
  ) -> some View {
    VStack(alignment: .leading, spacing: 0) {
      if isPanel, let item = placement.item {
        PreviewGlassDetailContent(item: item)
          .padding(14)
          .frame(width: width, alignment: .leading)
          .accessibilityAction(.escape, closeDetail)
          .transition(labelTransition)
      }

      ZStack(alignment: .leading) {
        if placement.visible {
          placementButton(
            placement,
            isPanel: isPanel,
            overflowExpanded: overflowExpanded
          )
          .frame(width: placement.width, height: PreviewGlassMetrics.itemHeight)
          .offset(x: buttonOffsetX)
        }
      }
      .frame(width: width, height: PreviewGlassMetrics.itemHeight, alignment: .leading)
    }
    .frame(width: width, alignment: .leading)
    .background {
      if isPanel {
        PreviewDismissalRegion(dismiss: closeDetail)
      }
    }
    .v30GlassSurface(
      interactive: !isPanel && placement.visible,
      in: RoundedRectangle(cornerRadius: isPanel ? 18 : 14, style: .continuous)
    )
    .v30GlassIdentity(placement.glassID, in: namespace, matchesNeighbors: false)
  }

  @ViewBuilder
  private func placementButton(
    _ placement: PreviewPlacement,
    isPanel: Bool,
    overflowExpanded: Bool
  ) -> some View {
    if let item = placement.item {
      PreviewGlassStatusButton(
        item: item,
        isExpanded: isPanel,
        showsButtonBezel: isPanel
      ) {
        if isPanel {
          closeDetail()
        } else {
          openDetail(item)
        }
      }
      .id(item.id)
    } else {
      PreviewGlassIconButton(
        systemImage: overflowExpanded ? "chevron.backward" : "chevron.forward",
        help: overflowExpanded ? .previewOverflowCollapse : .previewOverflowExpand
      ) {
        withAnimation(reduceMotion ? nil : .snappy(duration: 0.22)) {
          isOverflowExpanded.toggle()
        }
      }
      .id("overflow")
    }
  }

  private func resetControls() {
    expandedDetailID = nil
    isOverflowExpanded = false
    revealedCount = 0
  }

  // Start the next split while its predecessor is still moving.
  private func revealOverflow(to count: Int) async {
    if reduceMotion {
      revealedCount = count
      return
    }
    while revealedCount != count && !Task.isCancelled {
      withAnimation(.smooth(duration: 0.38)) {
        revealedCount += revealedCount < count ? 1 : -1
      }
      guard revealedCount != count else { return }
      do {
        try await Task.sleep(for: .milliseconds(70))
      } catch { return }
    }
  }

  private func openDetail(_ item: PreviewGlassStatusItem) {
    withAnimation(reduceMotion ? nil : .smooth(duration: 0.24)) {
      expandedDetailID = item.id
    }
  }

  private func closeDetail() {
    withAnimation(reduceMotion ? nil : .smooth(duration: 0.22)) {
      expandedDetailID = nil
    }
  }

  private func visiblePrefixCount(
    items: [PreviewGlassStatusItem],
    availableWidth: CGFloat
  ) -> Int {
    guard !items.isEmpty else { return 0 }
    if rowWidth(items) <= availableWidth {
      return items.count
    }
    for count in stride(from: items.count - 1, through: 0, by: -1) {
      let prefixWidth = rowWidth(Array(items.prefix(count)))
      let required =
        prefixWidth + (count > 0 ? PreviewGlassMetrics.itemGap : 0)
        + PreviewGlassMetrics.overflowButtonSize
      if required <= availableWidth {
        return count
      }
    }
    return 0
  }

  private func rowWidth(_ items: [PreviewGlassStatusItem]) -> CGFloat {
    guard !items.isEmpty else { return 0 }
    return items.reduce(0) { $0 + $1.estimatedWidth } + CGFloat(items.count - 1)
      * PreviewGlassMetrics.itemGap
  }
}

private struct PreviewPlacement: Identifiable {
  let item: PreviewGlassStatusItem?
  let center: CGPoint
  let width: CGFloat
  var visible = true
  var usesDisclosureID = false
  /// Stable accessibility/control identity; never changes when disclosure chrome morphs.
  var id: String { item?.id ?? "overflow" }
  /// Glass-effect identity; the disclosure surface can morph into the last item.
  var glassID: String { usesDisclosureID ? "overflow" : id }
}

private struct PreviewFloatingLayout {
  let statusAreaWidth: CGFloat
  let itemsAreaWidth: CGFloat
  let hasOverflow: Bool
  let isOverflowExpanded: Bool
  let collapsedCount: Int
  let revealTarget: Int
  let placements: [PreviewPlacement]
}

private struct PreviewGlassStatusButton: View {
  let item: PreviewGlassStatusItem
  let isExpanded: Bool
  let showsButtonBezel: Bool
  let action: () -> Void

  private var buttonWidth: CGFloat {
    // Collapsed glass supplies interactive feedback; only expanded panels inset
    // an accessoryBarAction bezel inside the shared glass container.
    showsButtonBezel
      ? max(1, item.estimatedWidth - 2 * PreviewGlassMetrics.zoomInset)
      : item.estimatedWidth
  }

  private var buttonHeight: CGFloat {
    showsButtonBezel
      ? PreviewGlassMetrics.itemHeight - 2 * PreviewGlassMetrics.zoomInset
      : PreviewGlassMetrics.itemHeight
  }

  private var accessibilityHelp: String {
    isExpanded
      ? String(localized: .previewDetailsHide)
      : String(localized: .previewDetailsShow)
  }

  var body: some View {
    ZStack {
      AccessoryBarActionSurface(
        accessibilityLabel: "\(item.title), \(item.compactText)",
        accessibilityHelp: accessibilityHelp,
        accessibilityValue: nil,
        width: buttonWidth,
        height: buttonHeight,
        borderShape: .capsule,
        isExpanded: isExpanded,
        showsButtonBezel: showsButtonBezel,
        action: action
      )

      HStack(spacing: PreviewGlassMetrics.iconSpacing) {
        Image(systemName: item.systemImage)
          .font(.system(size: 11, weight: .semibold))
          .frame(width: PreviewGlassMetrics.iconWidth)
          .accessibilityHidden(true)
        Text(item.compactText)
          .font(
            .system(
              size: PreviewGlassMetrics.itemFontSize,
              weight: .medium
            )
            .monospacedDigit()
          )
          .lineLimit(1)
          .fixedSize()
      }
      .padding(
        .horizontal,
        PreviewGlassMetrics.horizontalPadding - PreviewGlassMetrics.zoomInset
      )
      .frame(
        width: buttonWidth,
        height: buttonHeight
      )
      .foregroundStyle(.primary)
      .allowsHitTesting(false)
      // The overlay is decorative only; the underlying NSButton remains the sole AX element.
      .accessibilityRepresentation { EmptyView() }
    }
    .fixedSize()
  }
}

private struct PreviewGlassIconButton: View {
  let systemImage: String
  let help: LocalizedStringResource
  let action: () -> Void

  private var buttonSize: CGFloat {
    PreviewGlassMetrics.overflowButtonSize
  }

  private var helpText: String {
    String(localized: help)
  }

  var body: some View {
    ZStack {
      AccessoryBarActionSurface(
        accessibilityLabel: helpText,
        accessibilityHelp: helpText,
        accessibilityValue: nil,
        width: buttonSize,
        height: buttonSize,
        borderShape: .circle,
        isExpanded: nil,
        showsButtonBezel: false,
        action: action
      )

      Image(systemName: systemImage)
        .font(.system(size: 12, weight: .semibold))
        .frame(
          width: buttonSize,
          height: buttonSize
        )
        .foregroundStyle(.primary)
        .allowsHitTesting(false)
        .accessibilityRepresentation { EmptyView() }
    }
    .fixedSize()
  }
}

private struct PreviewProcessingGlass: View {
  let namespace: Namespace.ID

  var body: some View {
    HStack(spacing: PreviewGlassMetrics.iconSpacing) {
      ProgressView()
        .controlSize(.mini)
      Text(.postprocessRendering)
        .font(
          .system(
            size: PreviewGlassMetrics.itemFontSize,
            weight: .medium
          )
        )
        .lineLimit(1)
    }
    .frame(
      width: PreviewGlassMetrics.processingPillWidth,
      height: PreviewGlassMetrics.itemHeight
    )
    .v30GlassSurface(in: Capsule())
    .v30GlassIdentity("processing", in: namespace, matchesNeighbors: false)
    .accessibilityElement(children: .combine)
  }
}

private struct PreviewScanningGlass: View {
  let progress: PreviewScanProgress
  let namespace: Namespace.ID

  var body: some View {
    ViewThatFits(in: .horizontal) {
      fullRow
      mediumRow
      compactRow
    }
    .padding(.horizontal, 12)
    .padding(.vertical, 6)
    .frame(minHeight: PreviewGlassMetrics.itemHeight)
    .v30GlassSurface(in: Capsule())
    .v30GlassIdentity("scanning", in: namespace, matchesNeighbors: false)
    .accessibilityElement(children: .combine)
    .accessibilityLabel(progress.accessibilityText)
  }

  private var fullRow: some View {
    HStack(spacing: 10) {
      scanLabel
      progressIndicator
        .frame(width: 160)
      progressText
      if progress.totalRows > 0 && progress.progress > 0 {
        rowCountText
      }
    }
  }

  private var mediumRow: some View {
    HStack(spacing: 8) {
      scanLabel
      progressIndicator
        .frame(width: 90)
      progressText
    }
  }

  private var compactRow: some View {
    HStack(spacing: 8) {
      scanLabel
      progressText
    }
  }

  private var scanLabel: some View {
    Label(.scanScanning, systemImage: "arrow.triangle.2.circlepath")
      .font(.system(size: PreviewGlassMetrics.itemFontSize, weight: .medium))
      .lineLimit(1)
      .fixedSize(horizontal: true, vertical: false)
  }

  @ViewBuilder
  private var progressIndicator: some View {
    if progress.progress > 0 {
      ProgressView(value: progress.progress)
        .progressViewStyle(.linear)
    } else {
      ProgressView()
        .progressViewStyle(.linear)
    }
  }

  @ViewBuilder
  private var progressText: some View {
    if progress.progress > 0 {
      Text(progress.progress, format: .percent.precision(.fractionLength(0)))
        .font(
          .system(
            size: PreviewGlassMetrics.itemFontSize,
            weight: .medium
          )
          .monospacedDigit()
        )
        .foregroundStyle(.secondary)
        .lineLimit(1)
        .fixedSize(horizontal: true, vertical: false)
    } else {
      Text(.scanPreparing)
        .font(.system(size: PreviewGlassMetrics.itemFontSize, weight: .medium))
        .foregroundStyle(.secondary)
        .lineLimit(1)
        .fixedSize(horizontal: true, vertical: false)
    }
  }

  private var rowCountText: some View {
    Text(.scanRowProgress(progress.rowsReceived, progress.totalRows))
      .font(
        .system(
          size: PreviewGlassMetrics.itemFontSize,
          weight: .medium
        )
        .monospacedDigit()
      )
      .foregroundStyle(.secondary)
      .lineLimit(1)
      .fixedSize(horizontal: true, vertical: false)
  }
}

private struct PreviewGlassDetailContent: View {
  let item: PreviewGlassStatusItem

  var body: some View {
    VStack(alignment: .leading, spacing: 10) {
      Label(item.title, systemImage: item.systemImage)
        .font(.headline)

      Divider()

      Grid(alignment: .leading, horizontalSpacing: 12, verticalSpacing: 6) {
        ForEach(item.details) { detail in
          GridRow(alignment: .firstTextBaseline) {
            Text(detail.label)
              .font(.caption)
              .foregroundStyle(.secondary)
            Text(detail.value)
              .font(
                detail.monospaced
                  ? .system(.caption, design: .monospaced)
                  : .caption
              )
              .foregroundStyle(.primary)
              .fixedSize(horizontal: false, vertical: true)
          }
        }
      }
    }
  }
}

/// Observe local input without intercepting the action intended for the underlying view.
private struct PreviewDismissalRegion: NSViewRepresentable {
  let dismiss: () -> Void

  final class Region: NSView {
    var dismiss: (() -> Void)?
    private var monitor: Any?

    override func viewDidMoveToWindow() {
      super.viewDidMoveToWindow()
      stopObserving()
      guard let window else { return }
      NotificationCenter.default.addObserver(
        self, selector: #selector(closePanel), name: NSWindow.didResignKeyNotification,
        object: window
      )
      monitor = NSEvent.addLocalMonitorForEvents(
        matching: [
          .keyDown,
          .leftMouseDown,
          .rightMouseDown,
          .otherMouseDown,
          .scrollWheel,
          .magnify,
        ]
      ) { [weak self] event in
        guard let self, let window = self.window, event.window === window else {
          return event
        }
        if event.type == .keyDown,
          event.keyCode == 53,
          event.modifierFlags.intersection([.command, .control, .option]).isEmpty
        {
          self.closePanel()
          return nil
        }
        if event.type != .keyDown,
          !self.bounds.contains(self.convert(event.locationInWindow, from: nil))
        {
          self.closePanel()
        }
        return event
      }
    }

    @objc private func closePanel() {
      stopObserving()
      dismiss?()
    }

    func stopObserving() {
      NotificationCenter.default.removeObserver(
        self, name: NSWindow.didResignKeyNotification, object: nil)
      if let monitor { NSEvent.removeMonitor(monitor) }
      monitor = nil
    }
  }

  func makeNSView(context: Context) -> Region { Region() }

  func updateNSView(_ view: Region, context: Context) {
    view.dismiss = dismiss
  }

  static func dismantleNSView(_ view: Region, coordinator: ()) {
    view.stopObserving()
  }
}

private struct PreviewZoomControls: View {
  @Binding var zoom: CGFloat
  let isEnabled: Bool

  var body: some View {
    HStack(spacing: 0) {
      ZoomAction(symbol: "minus.magnifyingglass", help: .previewZoomOut) {
        zoom = max(1, zoom - 0.25)
      }
      .disabled(zoom <= 1.001)

      ZoomAction(
        title: Double(zoom).formatted(.percent.precision(.fractionLength(0))),
        help: .previewZoomReset(Double(1).formatted(.percent.precision(.fractionLength(0))))
      ) {
        zoom = 1
      }

      ZoomAction(symbol: "plus.magnifyingglass", help: .previewZoomIn) {
        zoom = min(3, zoom + 0.25)
      }
      .disabled(zoom >= 2.999)
    }
    .disabled(!isEnabled)
    .fixedSize()
    .padding(PreviewGlassMetrics.zoomInset)
    .v30GlassSurface(in: Capsule())
  }
}

/// Renders one control over a transparent native accessory-bar surface.
///
/// The native button owns hit testing, hover/pressed feedback, and accessibility;
/// the SwiftUI overlay provides a uniform semantic foreground and is hidden from accessibility.
private struct ZoomAction: View {
  var symbol: String?
  var title = ""
  let help: LocalizedStringResource
  let action: () -> Void

  @Environment(\.isEnabled) private var isEnabled

  private var width: CGFloat {
    symbol == nil ? PreviewGlassMetrics.zoomValueWidth : PreviewGlassMetrics.zoomIconWidth
  }

  private var foregroundStyle: AnyShapeStyle {
    isEnabled ? AnyShapeStyle(.primary) : AnyShapeStyle(.tertiary)
  }

  private var helpText: String {
    String(localized: help)
  }

  var body: some View {
    ZStack {
      AccessoryBarActionSurface(
        accessibilityLabel: helpText,
        accessibilityHelp: helpText,
        accessibilityValue: symbol == nil ? title : nil,
        width: width,
        height: PreviewGlassMetrics.zoomButtonHeight,
        borderShape: symbol == nil ? .capsule : .circle,
        isExpanded: nil,
        showsButtonBezel: true,
        action: action
      )
      .frame(width: width, height: PreviewGlassMetrics.zoomButtonHeight)

      Group {
        if let symbol {
          Image(systemName: symbol)
            .font(.system(size: 13, weight: .regular))
            .frame(
              width: PreviewGlassMetrics.zoomIconWidth,
              height: PreviewGlassMetrics.zoomButtonHeight
            )
            .accessibilityHidden(true)
        } else {
          Text(title)
            .font(
              .system(
                size: NSFont.smallSystemFontSize,
                weight: .medium
              )
              .monospacedDigit()
            )
            .frame(
              width: PreviewGlassMetrics.zoomValueWidth,
              height: PreviewGlassMetrics.zoomButtonHeight
            )
            .accessibilityHidden(true)
        }
      }
      .foregroundStyle(foregroundStyle)
      .allowsHitTesting(false)
      // The overlay is decorative only; the underlying NSButton remains the sole AX element.
      .accessibilityRepresentation { EmptyView() }
    }
    .fixedSize()
  }
}

private enum AccessoryBarBorderShape {
  case circle
  case capsule
}

private struct AccessoryBarActionSurface: NSViewRepresentable {
  let accessibilityLabel: String
  let accessibilityHelp: String
  let accessibilityValue: String?
  let width: CGFloat
  let height: CGFloat
  let borderShape: AccessoryBarBorderShape
  let isExpanded: Bool?
  let showsButtonBezel: Bool
  let action: () -> Void

  final class Coordinator: NSObject {
    var action: (() -> Void)?
    @objc func invoke() { action?() }
  }

  func makeCoordinator() -> Coordinator { Coordinator() }

  func makeNSView(context: Context) -> NSButton {
    let button = NSButton(
      title: "", target: context.coordinator, action: #selector(Coordinator.invoke))
    button.bezelStyle = .accessoryBarAction
    button.isBordered = showsButtonBezel
    button.showsBorderOnlyWhileMouseInside = showsButtonBezel
    if #available(macOS 26.0, *) {
      button.borderShape = borderShape == .circle ? .circle : .capsule
      button.tintProminence = .none
    }
    return button
  }

  func sizeThatFits(_ proposal: ProposedViewSize, nsView: NSButton, context: Context) -> CGSize? {
    CGSize(width: width, height: height)
  }

  func updateNSView(_ button: NSButton, context: Context) {
    context.coordinator.action = action
    button.isEnabled = context.environment.isEnabled
    button.isBordered = showsButtonBezel
    button.showsBorderOnlyWhileMouseInside = showsButtonBezel
    if #available(macOS 26.0, *) {
      button.borderShape = borderShape == .circle ? .circle : .capsule
    }
    button.toolTip = accessibilityHelp
    button.setAccessibilityLabel(accessibilityLabel)
    button.setAccessibilityHelp(accessibilityHelp)
    button.setAccessibilityValue(accessibilityValue)
    if let isExpanded {
      button.setAccessibilityExpanded(isExpanded)
    }
  }
}

/// A trackpad-zoomable, scrollable image preview backed by AppKit's `NSScrollView`.
///
/// `NSScrollView` provides the standard macOS magnification gesture, two-finger panning, and
/// overlay scroll bars. Its frame extends behind the toolbar so AppKit can render the system
/// scroll-edge pocket, while fitting, centering, and magnification use the remaining safe
/// viewport after `contentInsets`. The bound `zoom` value is expressed relative to that fitted
/// viewport: `1.0` fits the image inside it and larger values magnify around its visible center.
struct ZoomableImageView: NSViewRepresentable {
  let image: CGImage
  let accessibilityLabel: String
  let accessibilityValue: String
  @Binding var zoom: CGFloat
  var minimumZoom: CGFloat = 1.0
  var maximumZoom: CGFloat = 3.0

  func makeCoordinator() -> Coordinator {
    Coordinator(self)
  }

  func makeNSView(context: Context) -> ZoomableImageScrollView {
    let view = ZoomableImageScrollView()
    view.onMagnificationChange = { @MainActor [weak coordinator = context.coordinator] value in
      coordinator?.updateZoom(value)
    }
    return view
  }

  // The split view owns the viewport size. The document adapts to it inside AppKit.
  func sizeThatFits(
    _ proposal: ProposedViewSize,
    nsView: ZoomableImageScrollView,
    context: Context
  ) -> CGSize? {
    guard let width = proposal.width, let height = proposal.height,
      width.isFinite, height.isFinite
    else { return nil }
    return CGSize(width: width, height: height)
  }

  func updateNSView(_ nsView: ZoomableImageScrollView, context: Context) {
    context.coordinator.parent = self
    nsView.minMagnification = minimumZoom
    nsView.maxMagnification = maximumZoom
    nsView.display(image: image, label: accessibilityLabel, value: accessibilityValue)

    let clamped = min(max(zoom, minimumZoom), maximumZoom)
    if abs(nsView.magnification - clamped) > 0.001 {
      nsView.applyMagnification(clamped)
    }
  }

  @MainActor
  final class Coordinator {
    var parent: ZoomableImageView

    init(_ parent: ZoomableImageView) {
      self.parent = parent
    }

    func updateZoom(_ value: CGFloat) {
      let clamped = min(max(value, parent.minimumZoom), parent.maximumZoom)
      guard abs(parent.zoom - clamped) > 0.001 else { return }
      parent.zoom = clamped
    }
  }
}

final class ZoomableImageScrollView: NSScrollView {
  private let canvas = FlippedCanvasView()
  private let imageView = NSImageView()
  var onMagnificationChange: (@MainActor (CGFloat) -> Void)?

  override init(frame frameRect: NSRect) {
    super.init(frame: frameRect)
    configure()
  }

  required init?(coder: NSCoder) {
    super.init(coder: coder)
    configure()
  }

  deinit {
    NotificationCenter.default.removeObserver(self)
  }

  private func configure() {
    allowsMagnification = true
    // Image panning is two-dimensional; never lock trackpad scrolling to one dominant axis.
    usesPredominantAxisScrolling = false
    hasHorizontalScroller = true
    hasVerticalScroller = true
    autohidesScrollers = true
    // Overlay scrollers do not consume clip-view space, avoiding a layout feedback loop
    // between scroller visibility and the fitted canvas during trackpad zoom changes.
    scrollerStyle = .overlay
    // The view's frame reaches behind the toolbar; let AppKit reserve that safe-area band
    // for the scroll viewport, scrollers, and automatic scroll-edge pocket.
    automaticallyAdjustsContentInsets = true
    borderType = .noBorder
    clipsToBounds = false
    wantsLayer = true
    layer?.masksToBounds = false

    let clipView = NonClippingClipView()
    clipView.clipsToBounds = false
    clipView.wantsLayer = true
    clipView.layer?.masksToBounds = false
    contentView = clipView
    // Let the shared document backdrop continue under the floating controls.
    drawsBackground = false

    imageView.imageScaling = .scaleAxesIndependently
    imageView.imageAlignment = .alignCenter
    imageView.imageFrameStyle = .none
    imageView.wantsLayer = true
    imageView.layer?.masksToBounds = false
    imageView.setAccessibilityRole(.image)
    canvas.wantsLayer = true
    canvas.layer?.masksToBounds = false
    canvas.addSubview(imageView)
    documentView = canvas
    NotificationCenter.default.addObserver(
      self,
      selector: #selector(handleLiveMagnifyEnd(_:)),
      name: Notification.Name("NSScrollViewDidEndLiveMagnifyNotification"),
      object: self
    )
  }

  func display(image: CGImage, label: String, value: String) {
    let previousDocumentSize = canvas.frame.size
    let previousVisibleRect = safeDocumentVisibleRect
    let size = NSSize(width: image.width, height: image.height)
    imageView.image = NSImage(cgImage: image, size: size)
    imageView.setAccessibilityElement(true)
    imageView.setAccessibilityLabel(label)
    imageView.setAccessibilityValue(value)

    guard let fittedFrame = fittedCanvasFrame() else { return }
    let documentSizeChanged = fittedFrame.size != canvas.frame.size
    if documentSizeChanged,
      previousDocumentSize.width > 0, previousDocumentSize.height > 0,
      previousVisibleRect.width > 0, previousVisibleRect.height > 0
    {
      let centerX = previousVisibleRect.midX - canvas.frame.minX
      let centerY = previousVisibleRect.midY - canvas.frame.minY
      let normalizedCenter = NSPoint(
        x: min(max(centerX, 0), previousDocumentSize.width) / previousDocumentSize.width,
        y: min(max(centerY, 0), previousDocumentSize.height) / previousDocumentSize.height
      )
      applyCanvasFrame(fittedFrame)
      restoreVisibleCenter(normalizedCenter)
    } else {
      applyCanvasFrame(fittedFrame)
      if documentSizeChanged {
        reflectScrolledClipView(contentView)
      }
    }
  }

  func applyMagnification(_ value: CGFloat, centeredAt anchor: NSPoint? = nil) {
    guard abs(magnification - value) > 0.001 else { return }
    let center =
      anchor
      ?? NSPoint(
        x: safeDocumentVisibleRect.midX,
        y: safeDocumentVisibleRect.midY
      )
    setMagnification(value, centeredAt: center)
  }

  override func magnify(with event: NSEvent) {
    super.magnify(with: event)
    onMagnificationChange?(magnification)
  }

  override func scrollWheel(with event: NSEvent) {
    guard event.modifierFlags.contains(.control) else {
      super.scrollWheel(with: event)
      return
    }
    let delta = event.scrollingDeltaY
    guard delta != 0 else { return }
    let sensitivity: CGFloat = event.hasPreciseScrollingDeltas ? 0.01 : 0.12
    let target = min(
      max(magnification * exp(delta * sensitivity), minMagnification), maxMagnification)
    guard abs(target - magnification) > 0.001 else { return }
    let anchor = canvas.convert(event.locationInWindow, from: nil)
    applyMagnification(target, centeredAt: anchor)
    onMagnificationChange?(magnification)
  }

  override func layout() {
    super.layout()
    updateCanvasFrame()
  }

  @objc
  private func handleLiveMagnifyEnd(_ notification: Notification) {
    onMagnificationChange?(magnification)
  }

  /// The view-point viewport left after excluding AppKit's area insets. The scroll view frame
  /// reaches behind the toolbar; these insets come from the window's actual safe-area geometry.
  private var safeViewportSize: NSSize {
    NSSize(
      width: max(0, bounds.width - contentInsets.left - contentInsets.right),
      height: max(0, bounds.height - contentInsets.top - contentInsets.bottom)
    )
  }

  /// The safe visible rectangle in document coordinates, with the scaled clip-view insets
  /// excluded. AppKit keeps `NSClipView.contentInsets` in sync with magnification.
  private var safeDocumentVisibleRect: NSRect {
    let insets = contentView.contentInsets
    let clipBounds = contentView.bounds
    return NSRect(
      x: clipBounds.minX + insets.left,
      y: clipBounds.minY + insets.top,
      width: max(0, clipBounds.width - insets.left - insets.right),
      height: max(0, clipBounds.height - insets.top - insets.bottom)
    )
  }

  /// Computes the document frame for the current image at fit magnification. The safe viewport
  /// excludes the toolbar and persistent bottom dock so the default image never extends behind
  /// those controls; zoomed content may still scroll into the top scroll-edge pocket.
  private func fittedCanvasFrame() -> NSRect? {
    let viewport = safeViewportSize
    guard viewport.width > 0, viewport.height > 0,
      let image = imageView.image,
      image.size.width > 0, image.size.height > 0
    else {
      return nil
    }
    let padding: CGFloat = 36
    let availableWidth = max(120, viewport.width - padding * 2)
    let availableHeight = max(120, viewport.height - padding * 2)
    let scale = min(availableWidth / image.size.width, availableHeight / image.size.height)
    return NSRect(
      origin: .zero,
      size: NSSize(width: image.size.width * scale, height: image.size.height * scale)
    )
  }

  /// Sizes the document view to the fitted image rather than the viewport so scroll limits
  /// land on the image edges instead of on padding outside the image.
  private func applyCanvasFrame(_ fittedFrame: NSRect) {
    guard canvas.frame != fittedFrame else {
      if imageView.frame != canvas.bounds {
        imageView.frame = canvas.bounds
      }
      return
    }
    canvas.frame = fittedFrame
    imageView.frame = canvas.bounds
  }

  /// Keeps the same image point at the viewport center after the image size changes (for
  /// example cropped processed output versus the full raw capture).
  private func restoreVisibleCenter(_ normalizedCenter: NSPoint) {
    let insets = contentView.contentInsets
    let visibleSize = NSSize(
      width: max(0, contentView.bounds.width - insets.left - insets.right),
      height: max(0, contentView.bounds.height - insets.top - insets.bottom)
    )
    let documentSize = canvas.bounds.size
    guard visibleSize.width > 0, visibleSize.height > 0,
      documentSize.width > 0, documentSize.height > 0
    else {
      reflectScrolledClipView(contentView)
      return
    }
    let targetOrigin = NSPoint(
      x: normalizedCenter.x * documentSize.width - insets.left - visibleSize.width / 2,
      y: normalizedCenter.y * documentSize.height - insets.top - visibleSize.height / 2
    )
    let proposedBounds = NSRect(origin: targetOrigin, size: contentView.bounds.size)
    let constrainedBounds = contentView.constrainBoundsRect(proposedBounds)
    contentView.scroll(to: constrainedBounds.origin)
    reflectScrolledClipView(contentView)
  }

  private func updateCanvasFrame() {
    guard let fittedFrame = fittedCanvasFrame() else { return }
    let sizeChanged = canvas.frame.size != fittedFrame.size
    applyCanvasFrame(fittedFrame)
    if sizeChanged {
      reflectScrolledClipView(contentView)
    }
  }
}

private final class FlippedCanvasView: NSView {
  override var isFlipped: Bool { true }
}

private final class NonClippingClipView: NSClipView {
  override var wantsDefaultClipping: Bool { false }

  /// Keeps a document smaller than the viewport centered while scrolling and magnification
  /// still clamp to the document edges once the image fills the viewport.
  override func constrainBoundsRect(_ proposedBounds: NSRect) -> NSRect {
    var rect = super.constrainBoundsRect(proposedBounds)
    guard let documentView else { return rect }
    let documentSize = documentView.frame.size
    guard documentSize.width > 0, documentSize.height > 0 else { return rect }
    let insets = contentInsets
    let safeWidth = max(0, rect.width - insets.left - insets.right)
    let safeHeight = max(0, rect.height - insets.top - insets.bottom)
    if documentSize.width < safeWidth {
      rect.origin.x = -insets.left + (documentSize.width - safeWidth) / 2
    }
    if documentSize.height < safeHeight {
      rect.origin.y = -insets.top + (documentSize.height - safeHeight) / 2
    }
    return rect
  }
}
