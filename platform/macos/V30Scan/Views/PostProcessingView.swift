import SwiftUI

struct PaperPicker: View {
  @ObservedObject var model: AppModel
  let title: LocalizedStringResource
  @Binding var selection: PaperSpec

  private var containsSelection: Bool {
    model.systemPapers.contains(where: { $0.id == selection.id })
      || model.customPapers.contains(where: { $0.id == selection.id })
      || model.builtInPapers.contains(where: { $0.id == selection.id })
  }

  var body: some View {
    LabeledContent(String(localized: title)) {
      Picker("", selection: $selection) {
        if !model.systemPapers.isEmpty {
          Section(.paperSectionSystem) {
            ForEach(model.systemPapers) { paper in
              Text(paper.displayTitle).tag(paper)
            }
          }
        }
        if !model.customPapers.isEmpty {
          Section(.paperSectionCustom) {
            ForEach(model.customPapers) { paper in
              Text(.paperOptionFormat(paper.displayTitle, paper.dimensionText))
                .tag(paper)
            }
          }
        }
        Section(.paperSectionBuiltin) {
          ForEach(model.builtInPapers) { paper in
            Text(.paperOptionFormat(paper.displayTitle, paper.dimensionText))
              .tag(paper)
          }
        }
        if !containsSelection {
          Section(.paperSectionCurrent) {
            Text(.paperOptionFormat(selection.displayTitle, selection.dimensionText))
              .tag(selection)
          }
        }
      }
      .labelsHidden()
      .pickerStyle(.menu)
    }
  }
}

private enum ToneChannel: Int, CaseIterable, Identifiable {
  case red
  case green
  case blue

  var id: Int { rawValue }

  var title: String {
    switch self {
    case .red: String(localized: .postprocessToneRed)
    case .green: String(localized: .postprocessToneGreen)
    case .blue: String(localized: .postprocessToneBlue)
    }
  }
}

extension EditRecipe {
  fileprivate func tone(for channel: ToneChannel) -> ChannelToneSettings {
    switch channel {
    case .red: toneR
    case .green: toneG
    case .blue: toneB
    }
  }

  fileprivate mutating func setTone(_ tone: ChannelToneSettings, for channel: ToneChannel) {
    switch channel {
    case .red: toneR = tone
    case .green: toneG = tone
    case .blue: toneB = tone
    }
  }
}

struct PostProcessingInspector: View {
  @ObservedObject var model: AppModel
  @State private var toneChannel: ToneChannel = .red

  private var colorModeBinding: Binding<ScanColorMode> {
    Binding(
      get: { model.activeColorMode },
      set: { model.setOutputColorMode($0) }
    )
  }

  private var customWidthBinding: Binding<Int> {
    Binding(
      get: { model.recipe.customWidth },
      set: { model.recipe.customWidth = max(1, $0) }
    )
  }

  private var customHeightBinding: Binding<Int> {
    Binding(
      get: { model.recipe.customHeight },
      set: { model.recipe.customHeight = max(1, $0) }
    )
  }

  private var selectedTone: ChannelToneSettings {
    model.recipe.tone(for: toneChannel)
  }

  private var cropSummary: String {
    let width = model.recipe.crop.width.formatted(.percent.precision(.fractionLength(0)))
    let height = model.recipe.crop.height.formatted(.percent.precision(.fractionLength(0)))
    return String(localized: .postprocessOutputSummarySource(width, height))
  }

  private func toneBinding(_ keyPath: WritableKeyPath<ChannelToneSettings, Double>) -> Binding<
    Double
  > {
    Binding(
      get: { model.recipe.tone(for: toneChannel)[keyPath: keyPath] },
      set: { newValue in
        var tone = selectedTone
        tone[keyPath: keyPath] = newValue
        model.recipe.setTone(tone, for: toneChannel)
      }
    )
  }

  var body: some View {
    Form {
      outputSection
      cropSection
      calibrationSection
      backgroundSection
      autoSection
      toneColorSection
      colorBalanceSection
      levelsSection
      filterSection
    }
    .formStyle(.grouped)
    .scrollContentBackground(.hidden)
    .contentMargins(.trailing, 12, for: .scrollContent)
  }

  private var outputSection: some View {
    Section {
      InspectorPickerRow(.postprocessOutputColor, selection: colorModeBinding, style: .segmented) {
        ForEach(ScanColorMode.allCases) { mode in
          Text(mode.title).tag(mode)
        }
      }
      .disabled(model.isScanning)

      InspectorPickerRow(
        .postprocessOutputSize,
        selection: $model.recipe.outputTarget,
        style: .menu,
        description: model.recipe.outputTarget == .source
          ? String(localized: .postprocessOutputSourceHelp)
          : nil
      ) {
        ForEach(OutputTarget.allCases) { target in
          Text(target.title).tag(target)
        }
      }

      switch model.recipe.outputTarget {
      case .source:
        EmptyView()
      case .paper:
        PaperPicker(
          model: model,
          title: .postprocessTargetPaper,
          selection: $model.recipe.targetPaper
        )
        InspectorActionButtonsRow {
          Button(.paperManage) {
            model.showingPaperManager = true
          }
          .buttonStyle(.bordered)
          .controlSize(.small)
        }
        scaleModePicker
      case .customPixels:
        LabeledContent(String(localized: .postprocessCustomSize)) {
          HStack(spacing: 6) {
            TextField("", value: customWidthBinding, format: .number)
              .textFieldStyle(.roundedBorder)
              .frame(width: 72)
            Text(verbatim: "×")
              .foregroundStyle(.secondary)
            TextField("", value: customHeightBinding, format: .number)
              .textFieldStyle(.roundedBorder)
              .frame(width: 72)
            Text(.postprocessPixelUnit)
              .font(.caption)
              .foregroundStyle(.secondary)
          }
        }
        scaleModePicker
      }

      if model.recipe.outputTarget != .source {
        InspectorInfoRow(label: .postprocessOutputSummary, value: model.activeOutputSummary)
      }

      InspectorActionButtonsRow {
        Button(.postprocessOutputReset) {
          model.resetOutputSettings()
        }
        .buttonStyle(.bordered)
        .controlSize(.small)
        .disabled(model.isScanning)
      }
    } header: {
      Text(.postprocessOutput)
    } footer: {
      outputFooter
    }
  }

  private var cropSection: some View {
    Section {
      InspectorActionRow(
        label: .postprocessCropSelection,
        actionTitle: model.isCropEditing ? .commonDone : .postprocessCropEdit,
        isDisabled: model.currentResult == nil,
        description: cropSummary
      ) {
        model.toggleCropEditing()
      }

      InspectorActionButtonsRow {
        if model.recipe.outputTarget == .paper {
          Button(.postprocessCropMatchPaper) {
            model.recipe.crop = .centered(
              aspectRatio: model.recipe.targetPaper.aspectRatio, inset: 0.0)
          }
          .buttonStyle(.bordered)
          .controlSize(.small)
        }
        Button(.postprocessCropReset) {
          model.recipe.resetCrop()
        }
        .buttonStyle(.bordered)
        .controlSize(.small)
      }
    } header: {
      Text(.postprocessCrop)
    }
  }

  @ViewBuilder
  private var outputFooter: some View {
    if let validation = model.recipeValidationMessage {
      Label(validation, systemImage: "exclamationmark.triangle.fill")
        .font(.caption)
        .foregroundStyle(.red)
        .fixedSize(horizontal: false, vertical: true)
    }
  }

  private var scaleModePicker: some View {
    InspectorPickerRow(
      .postprocessScaleMode,
      selection: $model.recipe.scaleMode,
      style: .menu,
      description: model.recipe.scaleMode.explanation
    ) {
      ForEach(ScaleMode.allCases) { mode in
        Text(mode.title).tag(mode)
      }
    }
  }

  private var calibrationSection: some View {
    Section {
      Toggle(.postprocessCalibrationEnabled, isOn: $model.recipe.calibrationEnabled)
      InspectorSliderRow(
        title: .postprocessCalibrationStrength,
        value: $model.recipe.calibrationStrength,
        range: 0.0...1.0
      )
      .disabled(!model.recipe.calibrationEnabled)

      InspectorActionButtonsRow {
        Button(.postprocessCalibrationReset) {
          model.recipe.resetCalibration()
        }
        .buttonStyle(.bordered)
        .controlSize(.small)
      }
    } header: {
      Text(.postprocessCalibration)
    } footer: {
      if let result = model.currentResult, result.capture.shading == nil {
        InspectorFooterText(.postprocessCalibrationUnavailable)
      } else {
        InspectorFooterText(.postprocessCalibrationHelp)
      }
    }
  }

  private var autoSection: some View {
    Section {
      InspectorSliderRow(
        title: .postprocessAutoExposure,
        value: $model.recipe.auto.autoExposure,
        range: 0.0...1.0
      )
      InspectorSliderRow(
        title: .postprocessAutoBacklight,
        value: $model.recipe.auto.backlightCorrection,
        range: 0.0...1.0
      )
      InspectorSliderRow(
        title: .postprocessAutoColorRestoration,
        value: $model.recipe.auto.colorRestoration,
        range: 0.0...1.0
      )
      InspectorSliderRow(
        title: .postprocessAutoAde,
        value: $model.recipe.auto.ade,
        range: 0.0...1.0
      )
      InspectorActionButtonsRow {
        Button(.postprocessAutoReset) {
          model.recipe.resetAuto()
        }
        .buttonStyle(.bordered)
        .controlSize(.small)
      }
    } header: {
      Text(.postprocessAuto)
    } footer: {
      InspectorFooterText(.postprocessAutoHelp)
    }
  }

  private var backgroundSection: some View {
    Section {
      Toggle(.postprocessBackgroundEnabled, isOn: $model.recipe.backgroundNormalizationEnabled)
      Group {
        InspectorSliderRow(
          title: .postprocessBackgroundStrength,
          value: $model.recipe.backgroundNormalizationStrength,
          range: 0.0...1.0
        )
        InspectorSliderRow(
          title: .postprocessBackgroundScale,
          value: $model.recipe.backgroundNormalizationScale,
          range: 0.5...2.0,
          fractionDigits: 1
        )
        InspectorSliderRow(
          title: .postprocessBackgroundSmoothing,
          value: $model.recipe.backgroundNormalizationSmoothing,
          range: 0.0...1.0
        )
        InspectorSliderRow(
          title: .postprocessBackgroundInkProtection,
          value: $model.recipe.backgroundNormalizationInkProtection,
          range: 0.0...1.0
        )
        InspectorSliderRow(
          title: .postprocessBackgroundColorTolerance,
          value: $model.recipe.backgroundNormalizationColorTolerance,
          range: 0.0...1.0
        )
      }
      .disabled(!model.recipe.backgroundNormalizationEnabled)
      InspectorActionButtonsRow {
        Button(.postprocessBackgroundReset) {
          model.recipe.resetBackgroundNormalization()
        }
        .buttonStyle(.bordered)
        .controlSize(.small)
      }
    } header: {
      Text(.postprocessBackground)
    } footer: {
      InspectorFooterText(.postprocessBackgroundHelp)
    }
  }

  private var toneColorSection: some View {
    Section {
      InspectorSliderRow(
        title: .postprocessManualGamma,
        value: $model.recipe.gamma,
        range: 0.2...5.0
      )
      InspectorSliderRow(
        title: .postprocessManualBrightness,
        value: $model.recipe.brightness,
        range: -1.0...1.0
      )
      InspectorSliderRow(
        title: .postprocessManualContrast,
        value: $model.recipe.contrast,
        range: -1.0...1.0
      )
      InspectorSliderRow(
        title: .postprocessManualSaturation,
        value: $model.recipe.saturation,
        range: -1.0...1.0
      )

      InspectorActionButtonsRow {
        Button(.postprocessManualColorAdjustmentsReset) {
          model.recipe.resetToneAndColor()
        }
        .buttonStyle(.bordered)
        .controlSize(.small)
      }
    } header: {
      Text(.postprocessManualColorAdjustments)
    }
  }

  private var colorBalanceSection: some View {
    Section {
      InspectorSliderRow(
        title: .postprocessToneRed,
        value: $model.recipe.colorBalance.red,
        range: -1.0...1.0
      )
      InspectorSliderRow(
        title: .postprocessToneGreen,
        value: $model.recipe.colorBalance.green,
        range: -1.0...1.0
      )
      InspectorSliderRow(
        title: .postprocessToneBlue,
        value: $model.recipe.colorBalance.blue,
        range: -1.0...1.0
      )

      InspectorActionButtonsRow {
        Button(.postprocessManualColorBalanceReset) {
          model.recipe.resetColorBalance()
        }
        .buttonStyle(.bordered)
        .controlSize(.small)
      }
    } header: {
      Text(.postprocessManualColorBalance)
    }
  }

  private var levelsSection: some View {
    Section {
      InspectorPickerRow(.postprocessToneChannel, selection: $toneChannel, style: .segmented) {
        ForEach(ToneChannel.allCases) { channel in
          Text(channel.title).tag(channel)
        }
      }

      InspectorSliderRow(
        title: .postprocessToneShadowInput,
        value: toneBinding(\.shadowInput),
        range: 0.0...0.49
      )
      InspectorSliderRow(
        title: .postprocessToneHighlightInput,
        value: toneBinding(\.highlightInput),
        range: 0.51...1.0
      )
      InspectorSliderRow(
        title: .postprocessToneShadowOutput,
        value: toneBinding(\.shadowOutput),
        range: 0.0...0.49
      )
      InspectorSliderRow(
        title: .postprocessToneHighlightOutput,
        value: toneBinding(\.highlightOutput),
        range: 0.51...1.0
      )
      InspectorSliderRow(
        title: .postprocessToneGamma,
        value: toneBinding(\.gamma),
        range: 0.2...5.0
      )

      InspectorActionButtonsRow {
        Button(.postprocessManualLevelsReset) {
          model.recipe.resetLevels()
        }
        .buttonStyle(.bordered)
        .controlSize(.small)
      }
    } header: {
      Text(.postprocessManualLevels)
    }
  }

  private var filterSection: some View {
    Section {
      InspectorSliderRow(
        title: .postprocessFilterDescreen,
        value: $model.recipe.filters.descreen,
        range: 0.0...1.0
      )
      InspectorSliderRow(
        title: .postprocessFilterDust,
        value: $model.recipe.filters.dustRemoval,
        range: 0.0...1.0
      )
      InspectorSliderRow(
        title: .postprocessFilterGrain,
        value: $model.recipe.filters.grainReduction,
        range: 0.0...1.0
      )
      InspectorSliderRow(
        title: .postprocessFilterSharpen,
        value: $model.recipe.unsharpAmount,
        range: 0.0...3.0
      )
      InspectorSliderRow(
        title: .postprocessFilterSharpenRadius,
        value: $model.recipe.unsharpRadius,
        range: 0.2...12.0
      )
      InspectorToggleRow(
        title: .postprocessBinaryOrdered,
        isOn: $model.recipe.orderedDither,
        description: model.activeColorMode == .binary
          ? String(localized: .postprocessBinaryOrderedHelp)
          : String(localized: .postprocessBinaryOrderedRequiresBinary)
      )
      .disabled(model.activeColorMode != .binary)

      InspectorActionButtonsRow {
        Button(.postprocessFiltersReset) {
          model.recipe.resetFilters()
        }
        .buttonStyle(.bordered)
        .controlSize(.small)
      }
    } header: {
      Text(.postprocessFilters)
    }
  }
}

struct PaperManagerView: View {
  @ObservedObject var model: AppModel
  @Environment(\.dismiss) private var dismiss
  @FocusState private var isNameFocused: Bool
  @State private var name = ""
  @State private var widthMM = PaperSpec.a4.widthMillimeters
  @State private var heightMM = PaperSpec.a4.heightMillimeters

  private var trimmedName: String {
    name.trimmingCharacters(in: .whitespacesAndNewlines)
  }

  private var candidate: PaperSpec {
    PaperSpec(
      id: "preview",
      name: trimmedName,
      widthInches: widthMM / 25.4,
      heightInches: heightMM / 25.4,
      source: .custom
    )
  }

  private var validationMessage: String? {
    if !name.isEmpty, trimmedName.isEmpty {
      return String(localized: .paperNameRequired)
    }
    guard !trimmedName.isEmpty else { return nil }
    return candidate.validationMessage
  }

  private var canSave: Bool {
    !trimmedName.isEmpty && candidate.validationMessage == nil
  }

  var body: some View {
    NavigationStack {
      Form {
        customPapersSection
        addPaperSection
        systemPapersSection
      }
      .formStyle(.grouped)
      .navigationTitle(.paperManagerTitle)
      .toolbar {
        ToolbarItem(placement: .cancellationAction) {
          Button(.commonClose) {
            dismiss()
          }
          .keyboardShortcut(.cancelAction)
        }
      }
    }
    .frame(minWidth: 560, idealWidth: 560, minHeight: 580, idealHeight: 620)
    .onAppear {
      isNameFocused = true
    }
  }

  private var customPapersSection: some View {
    Section {
      if model.customPapers.isEmpty {
        Text(.paperCustomEmpty)
          .foregroundStyle(.secondary)
          .frame(maxWidth: .infinity, alignment: .leading)
      } else {
        ForEach(model.customPapers) { paper in
          HStack(alignment: .firstTextBaseline, spacing: 12) {
            VStack(alignment: .leading, spacing: 2) {
              Text(paper.displayTitle)
              InspectorCaptionText(text: paper.dimensionText)
            }
            Spacer(minLength: 12)
            Button(role: .destructive) {
              model.deleteCustomPaper(paper)
            } label: {
              Label(.commonDelete, systemImage: "trash")
            }
            .buttonStyle(.bordered)
            .controlSize(.small)
          }
        }
      }
    } header: {
      Text(.paperSectionCustom)
    } footer: {
      InspectorFooterText(.paperManagerSubtitle)
    }
  }

  private var addPaperSection: some View {
    Section {
      TextField(text: $name, prompt: Text(.paperCustomNamePrompt)) {
        Text(.paperCustomName)
      }
      .focused($isNameFocused)

      TextField(
        value: $widthMM,
        format: .number.precision(.fractionLength(1))
      ) {
        Text(.paperCustomWidthMM)
      }

      TextField(
        value: $heightMM,
        format: .number.precision(.fractionLength(1))
      ) {
        Text(.paperCustomHeightMM)
      }

      LabeledContent {
        Text(candidate.dimensionText)
          .font(.body.monospacedDigit())
          .foregroundStyle(.secondary)
          .multilineTextAlignment(.trailing)
          .fixedSize(horizontal: false, vertical: true)
      } label: {
        Text(.paperCustomSize)
      }

      if let validationMessage {
        Label(validationMessage, systemImage: "exclamationmark.triangle.fill")
          .font(.caption)
          .foregroundStyle(.red)
          .fixedSize(horizontal: false, vertical: true)
      }

      HStack {
        Spacer(minLength: 0)
        Button(.paperCustomSave) {
          if model.addCustomPaper(
            name: name,
            widthMillimeters: widthMM,
            heightMillimeters: heightMM
          ) {
            name = ""
            isNameFocused = true
          }
        }
        .buttonStyle(.borderedProminent)
        .keyboardShortcut(.defaultAction)
        .disabled(!canSave)
      }
    } header: {
      Text(.paperCustomAdd)
    }
  }

  private var systemPapersSection: some View {
    Section {
      HStack(spacing: 12) {
        Text(.paperManagerSystemCount(Int32(model.systemPapers.count)))
          .foregroundStyle(.secondary)
        Spacer(minLength: 12)
        Button(.paperManagerRefreshSystem) {
          model.refreshSystemPapers()
        }
        .buttonStyle(.bordered)
        .controlSize(.small)
      }

      ForEach(model.systemPapers) { paper in
        LabeledContent {
          Text(paper.dimensionText)
            .font(.caption)
            .foregroundStyle(.secondary)
            .multilineTextAlignment(.trailing)
            .fixedSize(horizontal: false, vertical: true)
        } label: {
          Text(paper.displayTitle)
        }
      }
    } header: {
      Text(.paperSectionSystem)
    } footer: {
      if model.systemPapers.isEmpty {
        InspectorFooterText(.paperManagerNoSystem)
      }
    }
  }
}

struct CropEditorView: View {
  let capture: ScanCapture
  @Binding var crop: NormalizedCropRect

  var body: some View {
    GeometryReader { proxy in
      let available = CGSize(
        width: max(120, proxy.size.width - 72),
        height: max(120, proxy.size.height - 72)
      )
      let scale = min(
        available.width / max(1, CGFloat(capture.width)),
        available.height / max(1, CGFloat(capture.height))
      )
      let imageSize = CGSize(
        width: CGFloat(capture.width) * scale,
        height: CGFloat(capture.height) * scale
      )
      let imageRect = CGRect(
        x: (proxy.size.width - imageSize.width) / 2,
        y: (proxy.size.height - imageSize.height) / 2,
        width: imageSize.width,
        height: imageSize.height
      )
      ZStack(alignment: .topLeading) {
        Color(nsColor: .underPageBackgroundColor)
        Image(decorative: capture.rawImage, scale: 1)
          .resizable()
          .interpolation(.high)
          .aspectRatio(contentMode: .fit)
          .frame(width: imageRect.width, height: imageRect.height)
          .position(x: imageRect.midX, y: imageRect.midY)
        CropOverlay(crop: $crop, imageRect: imageRect)
      }
      .frame(width: proxy.size.width, height: proxy.size.height)
    }
    .clipped()
  }
}

private struct CropOverlay: View {
  @Binding var crop: NormalizedCropRect
  let imageRect: CGRect
  @State private var moveStart: NormalizedCropRect?

  private var cropRect: CGRect {
    CGRect(
      x: imageRect.minX + CGFloat(crop.left) * imageRect.width,
      y: imageRect.minY + CGFloat(crop.top) * imageRect.height,
      width: CGFloat(crop.width) * imageRect.width,
      height: CGFloat(crop.height) * imageRect.height
    )
  }

  var body: some View {
    ZStack(alignment: .topLeading) {
      Color.black.opacity(0.42)
        .frame(width: imageRect.width, height: max(0, cropRect.minY - imageRect.minY))
        .position(x: imageRect.midX, y: (imageRect.minY + cropRect.minY) / 2)
      Color.black.opacity(0.42)
        .frame(width: imageRect.width, height: max(0, imageRect.maxY - cropRect.maxY))
        .position(x: imageRect.midX, y: (cropRect.maxY + imageRect.maxY) / 2)
      Color.black.opacity(0.42)
        .frame(width: max(0, cropRect.minX - imageRect.minX), height: cropRect.height)
        .position(x: (imageRect.minX + cropRect.minX) / 2, y: cropRect.midY)
      Color.black.opacity(0.42)
        .frame(width: max(0, imageRect.maxX - cropRect.maxX), height: cropRect.height)
        .position(x: (cropRect.maxX + imageRect.maxX) / 2, y: cropRect.midY)

      Rectangle()
        .fill(Color.clear)
        .frame(width: cropRect.width, height: cropRect.height)
        .contentShape(Rectangle())
        .overlay {
          Rectangle()
            .stroke(Color.accentColor, lineWidth: 2)
        }
        .position(x: cropRect.midX, y: cropRect.midY)
        .gesture(moveGesture)

      CropHandle(crop: $crop, imageRect: imageRect, corner: .topLeft)
      CropHandle(crop: $crop, imageRect: imageRect, corner: .topRight)
      CropHandle(crop: $crop, imageRect: imageRect, corner: .bottomLeft)
      CropHandle(crop: $crop, imageRect: imageRect, corner: .bottomRight)
    }
  }

  private var moveGesture: some Gesture {
    DragGesture(minimumDistance: 1)
      .onChanged { value in
        if moveStart == nil {
          moveStart = crop
        }
        guard let start = moveStart else { return }
        let dx = Double(value.translation.width / max(1, imageRect.width))
        let dy = Double(value.translation.height / max(1, imageRect.height))
        var moved = start
        moved.left = min(max(start.left + dx, 0), 1 - start.width)
        moved.top = min(max(start.top + dy, 0), 1 - start.height)
        crop = moved
      }
      .onEnded { _ in
        moveStart = nil
      }
  }
}

private enum CropCorner {
  case topLeft
  case topRight
  case bottomLeft
  case bottomRight
}

private struct CropHandle: View {
  @Binding var crop: NormalizedCropRect
  let imageRect: CGRect
  let corner: CropCorner
  @State private var startCrop: NormalizedCropRect?

  private var position: CGPoint {
    let x = corner == .topLeft || corner == .bottomLeft ? crop.left : crop.left + crop.width
    let y = corner == .topLeft || corner == .topRight ? crop.top : crop.top + crop.height
    return CGPoint(
      x: imageRect.minX + CGFloat(x) * imageRect.width,
      y: imageRect.minY + CGFloat(y) * imageRect.height
    )
  }

  var body: some View {
    Circle()
      .fill(Color.white)
      .frame(width: 13, height: 13)
      .overlay {
        Circle().stroke(Color.accentColor, lineWidth: 2)
      }
      .shadow(radius: 2)
      .position(position)
      .gesture(dragGesture)
      .accessibilityHidden(true)
  }

  private var dragGesture: some Gesture {
    DragGesture(minimumDistance: 1)
      .onChanged { value in
        if startCrop == nil {
          startCrop = crop
        }
        guard let start = startCrop else { return }
        let dx = Double(value.translation.width / max(1, imageRect.width))
        let dy = Double(value.translation.height / max(1, imageRect.height))
        let minimum = 0.03
        var rect = start
        switch corner {
        case .topLeft:
          let right = start.left + start.width
          let bottom = start.top + start.height
          let newLeft = min(max(start.left + dx, 0), right - minimum)
          let newTop = min(max(start.top + dy, 0), bottom - minimum)
          rect.left = newLeft
          rect.width = right - newLeft
          rect.top = newTop
          rect.height = bottom - newTop
        case .topRight:
          let bottom = start.top + start.height
          let newRight = min(max(start.left + start.width + dx, start.left + minimum), 1)
          let newTop = min(max(start.top + dy, 0), bottom - minimum)
          rect.width = newRight - start.left
          rect.top = newTop
          rect.height = bottom - newTop
        case .bottomLeft:
          let right = start.left + start.width
          let newLeft = min(max(start.left + dx, 0), right - minimum)
          let newBottom = min(max(start.top + start.height + dy, start.top + minimum), 1)
          rect.left = newLeft
          rect.width = right - newLeft
          rect.height = newBottom - start.top
        case .bottomRight:
          let newRight = min(max(start.left + start.width + dx, start.left + minimum), 1)
          let newBottom = min(max(start.top + start.height + dy, start.top + minimum), 1)
          rect.width = newRight - start.left
          rect.height = newBottom - start.top
        }
        crop = rect.clamped()
      }
      .onEnded { _ in
        startCrop = nil
      }
  }
}
