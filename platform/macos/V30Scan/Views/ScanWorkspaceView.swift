import SwiftUI

private enum InspectorTab: Hashable {
  case scan
  case postprocess
}

struct ScanWorkspaceView: View {
  @ObservedObject var model: AppModel
  @State private var zoom: CGFloat = 1.0

  private var previewItems: [PreviewGlassStatusItem] {
    guard let result = model.currentResult else { return [] }
    return makePreviewGlassStatusItems(
      for: result,
      showsOriginal: model.previewShowsOriginal
    )
  }

  private var scanProgress: PreviewScanProgress? {
    guard model.isScanning else { return nil }
    return PreviewScanProgress(
      progress: model.progress,
      rowsReceived: model.rowsReceived,
      totalRows: model.totalRows,
      accessibilityText: model.progressStatusText
    )
  }

  var body: some View {
    ZStack(alignment: .bottom) {
      PreviewPane(model: model, zoom: $zoom)
        .frame(maxWidth: .infinity, maxHeight: .infinity)
        .safeAreaInset(edge: .bottom, spacing: 0) {
          Color.clear
            .frame(height: PreviewGlassMetrics.dockReserveHeight)
        }

      PreviewFloatingControls(
        items: previewItems,
        zoom: $zoom,
        zoomEnabled: model.currentResult != nil && !model.isCropEditing,
        showsZoom: model.currentResult != nil && !model.isScanning,
        scanning: scanProgress,
        isRendering: model.isRendering
      )
      .padding(.horizontal, PreviewGlassMetrics.horizontalInset)
      .padding(.bottom, PreviewGlassMetrics.bottomInset)
    }
    .frame(maxWidth: .infinity, maxHeight: .infinity)
    .background(Color(nsColor: .underPageBackgroundColor))
    .onChange(of: model.currentResult?.id) { _, _ in
      zoom = 1.0
    }
  }
}

struct ScanInspectorPanel: View {
  @ObservedObject var model: AppModel
  @State private var inspectorTab: InspectorTab = .scan

  var body: some View {
    inspectorTabs
      .padding(.top, 20)
  }

  @ViewBuilder
  private var inspectorTabs: some View {
    if #available(macOS 15.0, *) {
      TabView(selection: $inspectorTab) {
        Tab(String(localized: .commonScan), systemImage: "viewfinder", value: InspectorTab.scan) {
          ScanInspector(model: model)
        }
        Tab(
          String(localized: .inspectorTabPostprocess),
          systemImage: "slider.horizontal.3",
          value: InspectorTab.postprocess
        ) {
          PostProcessingInspector(model: model)
        }
      }
    } else {
      TabView(selection: $inspectorTab) {
        ScanInspector(model: model)
          .tabItem {
            Label(.commonScan, systemImage: "viewfinder")
          }
          .tag(InspectorTab.scan)
        PostProcessingInspector(model: model)
          .tabItem {
            Label(.inspectorTabPostprocess, systemImage: "slider.horizontal.3")
          }
          .tag(InspectorTab.postprocess)
      }
    }
  }
}

private struct PreviewPane: View {
  @ObservedObject var model: AppModel
  @Binding var zoom: CGFloat

  var body: some View {
    previewContent
      .frame(maxWidth: .infinity, maxHeight: .infinity)
      .background(Color(nsColor: .underPageBackgroundColor))
  }

  @ViewBuilder
  private var previewContent: some View {
    if let result = model.currentResult {
      if model.isCropEditing {
        CropEditorView(capture: result.capture, crop: $model.recipe.crop)
          .frame(maxWidth: .infinity, maxHeight: .infinity)
      } else {
        ZoomableImageView(
          image: model.previewShowsOriginal ? result.capture.rawImage : result.processedImage,
          accessibilityLabel: String(localized: .scanPreview),
          accessibilityValue: model.displayedPixelSummary,
          zoom: $zoom
        )
        .frame(maxWidth: .infinity, maxHeight: .infinity)
        // Extend only the scroll view behind the toolbar so macOS can apply its
        // automatic scroll-edge treatment and keep the image viewport unchanged.
        .ignoresSafeArea(.container, edges: .top)
      }
    } else if model.isScanning {
      ZStack {
        Color(nsColor: .underPageBackgroundColor)
        ContentUnavailableView {
          Label(.scanScanning, systemImage: "arrow.triangle.2.circlepath")
        } description: {
          Text(model.progressStatusText)
            .multilineTextAlignment(.center)
        }
      }
    } else {
      ZStack {
        Color(nsColor: .underPageBackgroundColor)
        ContentUnavailableView {
          Label(.scanEmptyTitle, systemImage: "viewfinder")
        } description: {
          Text(model.emptyScanDescription)
            .multilineTextAlignment(.center)
            .frame(maxWidth: 420)
        } actions: {
          Button {
            model.startPreviewScan()
          } label: {
            Label(model.scanActionTitle, systemImage: "viewfinder")
          }
          .buttonStyle(.borderedProminent)
          .controlSize(.large)
          .disabled(!model.canScan)
          .keyboardShortcut("r", modifiers: .command)

          if model.backend == .device && !model.connectionState.isConnected {
            Button {
              model.refreshDevices()
            } label: {
              Label(.commonRefresh, systemImage: "arrow.clockwise")
            }
            .buttonStyle(.bordered)
            .controlSize(.large)
            .disabled(model.isRefreshingDevices)
          }
        }
      }
    }
  }
}

private struct ScanInspector: View {
  @ObservedObject var model: AppModel

  private let resolutionChoices = [100, 200, 300, 600, 1200, 2400, 4800]

  private var backendBinding: Binding<ScanBackend> {
    Binding(
      get: { model.backend },
      set: { model.setBackend($0) }
    )
  }

  private var blockLinesBinding: Binding<Int> {
    Binding(
      get: { Int(model.configuration.blockLines) },
      set: { model.configuration.blockLines = UInt32(min(max($0, 1), 255)) }
    )
  }

  var body: some View {
    Form {
      deviceSection
      optionsSection
      actionSection
    }
    .formStyle(.grouped)
    .scrollContentBackground(.hidden)
    .contentMargins(.trailing, 12, for: .scrollContent)
  }

  private var deviceSection: some View {
    Section {
      InspectorInfoRow(label: .commonScanner, value: model.deviceInfo.name)

      if model.availableBackends.count > 1 {
        InspectorPickerRow(.commonBackend, selection: backendBinding, style: .segmented) {
          ForEach(model.availableBackends) { backend in
            Text(backend.title).tag(backend)
          }
        }
        .disabled(model.isScanning)
      }

      LabeledContent {
        HStack(spacing: 8) {
          InspectorStatusValue(
            text: model.connectionStatusText,
            tint: connectionStatusTint(backend: model.backend, state: model.connectionState)
          )
          if model.backend == .device {
            Button {
              model.refreshDevices()
            } label: {
              Image(systemName: "arrow.clockwise")
            }
            .buttonStyle(.borderless)
            .controlSize(.small)
            .help(.commonRefresh)
            .accessibilityLabel(.commonRefresh)
            .disabled(model.isScanning || model.isRefreshingDevices)
          }
        }
      } label: {
        InspectorRowLabel(
          title: .commonStatus,
          description: model.backend == .mock || !model.connectionState.isConnected
            ? model.connectionDetailText
            : nil
        )
      }
      .inspectorAccessibilityHint(
        model.backend == .mock || !model.connectionState.isConnected
          ? model.connectionDetailText
          : nil
      )

      if model.backend == .device {
        InspectorActionRow(
          label: .firmwareTitle,
          actionTitle: model.firmwareName == nil ? .firmwareChoose : .firmwareChange,
          isDisabled: model.isScanning,
          description: model.firmwareName == nil
            ? String(localized: .firmwareRequiredHint)
            : nil
        ) {
          model.chooseFirmware()
        }

        if let firmwareName = model.firmwareName {
          VStack(alignment: .leading, spacing: 3) {
            Text(firmwareName)
              .font(.callout.weight(.medium))
              .lineLimit(1)
              .truncationMode(.middle)
            if let location = model.firmwareLocation {
              Text(location)
                .font(.caption)
                .foregroundStyle(.secondary)
                .lineLimit(1)
                .truncationMode(.middle)
                .textSelection(.enabled)
                .help(location)
            }
          }
          .frame(maxWidth: .infinity, alignment: .leading)

          firmwareStatusView

          InspectorActionButtonsRow {
            Button(role: .destructive) {
              model.clearFirmware()
            } label: {
              Text(.firmwareClear)
            }
            .buttonStyle(.bordered)
            .controlSize(.small)
            .disabled(model.isScanning)
          }
        }
      }
    } header: {
      Text(.commonDevice)
    }
  }

  @ViewBuilder
  private var firmwareStatusView: some View {
    switch model.firmwareValidation {
    case .none:
      EmptyView()
    case .checking:
      HStack(spacing: 6) {
        ProgressView()
          .controlSize(.mini)
        Text(.firmwareChecking)
      }
      .font(.caption)
      .foregroundStyle(.secondary)
    case .valid(_):
      Label(.firmwareValid, systemImage: "checkmark.circle.fill")
        .font(.caption)
        .foregroundStyle(.green)
        .fixedSize(horizontal: false, vertical: true)
    case .mismatch(_):
      Label(.firmwareMismatch, systemImage: "exclamationmark.triangle.fill")
        .font(.caption)
        .foregroundStyle(.orange)
        .fixedSize(horizontal: false, vertical: true)
    case .unreadable(let message):
      Label(.firmwareUnreadableDetail(message), systemImage: "xmark.octagon.fill")
        .font(.caption)
        .foregroundStyle(.red)
        .fixedSize(horizontal: false, vertical: true)
    }
  }

  private var optionsSection: some View {
    Section {
      InspectorPickerRow(.scanResolution, selection: $model.configuration.dpi, style: .menu) {
        ForEach(resolutionChoices, id: \.self) { dpi in
          Text(.scanDpiValue(Int32(dpi))).tag(dpi)
        }
      }
      .disabled(model.isScanning)

      InspectorPickerRow(.scanBitDepth, selection: $model.configuration.bitDepth, style: .segmented)
      {
        ForEach(ScanBitDepth.allCases) { depth in
          Text(depth.title).tag(depth)
        }
      }
      .disabled(model.isScanning)

      PaperPicker(model: model, title: .scanPaper, selection: $model.configuration.paper)
        .disabled(model.isScanning)

      InspectorActionButtonsRow {
        Button(.paperManage) {
          model.showingPaperManager = true
        }
        .buttonStyle(.bordered)
        .controlSize(.small)
        .disabled(model.isScanning)
      }

      InspectorInfoRow(label: .scanRawCaptureDimensions, value: model.rawCaptureDimensionsSummary)
      InspectorInfoRow(label: .scanRawCaptureSize, value: model.rawCaptureSizeSummary)

      DisclosureGroup {
        InspectorStepperRow(
          title: .scanBlockLines,
          value: blockLinesBinding,
          range: 1...255,
          description: String(localized: .scanBlockLinesHelp)
        )
      } label: {
        Text(.scanAdvanced)
      }
    } header: {
      Text(.scanOptions)
    } footer: {
      optionsFooter
    }
  }

  @ViewBuilder
  private var optionsFooter: some View {
    VStack(alignment: .leading, spacing: 6) {
      Text(.scanRawCaptureNote)
      if model.backend == .mock, model.usesReducedSample {
        Text(.scanDemoSampleDescription)
      } else if model.backend == .device {
        if let validation = model.realConfigurationValidationMessage {
          Label(validation, systemImage: "exclamationmark.triangle.fill")
            .foregroundStyle(.red)
        } else {
          Text(.scanRealFullAreaNote)
        }
      }
    }
    .font(.caption)
    .foregroundStyle(.secondary)
    .fixedSize(horizontal: false, vertical: true)
  }

  private var actionSection: some View {
    Section {
      if model.isScanning {
        VStack(alignment: .leading, spacing: 8) {
          if model.progress > 0 {
            ProgressView(value: model.progress)
          } else {
            ProgressView()
              .progressViewStyle(.linear)
          }
          HStack(spacing: 12) {
            if model.progress > 0 {
              Text(model.progress, format: .percent.precision(.fractionLength(0)))
                .font(.callout.monospacedDigit().weight(.medium))
            } else {
              Text(.scanPreparing)
                .font(.caption)
                .foregroundStyle(.secondary)
            }
            Spacer(minLength: 0)
            if model.totalRows > 0, model.progress > 0 {
              Text(.scanRowProgress(model.rowsReceived, model.totalRows))
                .font(.caption.monospacedDigit())
                .foregroundStyle(.secondary)
            }
          }
        }

        Button(role: .cancel) {
          model.cancelScan()
        } label: {
          Label(.scanActionCancel, systemImage: "stop.circle")
            .frame(maxWidth: .infinity)
        }
        .buttonStyle(.bordered)
        .controlSize(.large)
      } else {
        Button {
          model.startPreviewScan()
        } label: {
          Label(model.scanActionTitle, systemImage: "viewfinder")
            .frame(maxWidth: .infinity)
        }
        .buttonStyle(.borderedProminent)
        .controlSize(.large)
        .disabled(!model.canScan)
      }

      InspectorInfoRow(label: .commonStatus, value: model.statusMessage, selectable: false)
    } header: {
      Text(.scanActions)
    }
  }
}
