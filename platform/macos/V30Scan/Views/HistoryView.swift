import SwiftUI

struct HistoryView: View {
  @ObservedObject var model: AppModel
  @State private var zoom: CGFloat = 1.0

  var body: some View {
    Group {
      if model.history.isEmpty {
        emptyState
      } else if let result = model.displayedHistoryResult {
        HistoryPreviewPane(model: model, result: result, zoom: $zoom)
      } else {
        choosePrompt
      }
    }
    .frame(maxWidth: .infinity, maxHeight: .infinity)
    .background(Color(nsColor: .underPageBackgroundColor))
    .onAppear {
      ensureSelection()
    }
    .onChange(of: model.history.count) { _, _ in
      ensureSelection()
    }
    .onChange(of: model.currentResult?.id) { _, _ in
      zoom = 1.0
    }
  }

  private func ensureSelection() {
    guard model.displayedHistoryResult == nil, let first = model.history.first else {
      return
    }
    model.historySelection = first.id
  }

  private var emptyState: some View {
    ContentUnavailableView {
      Label(.historyEmptyTitle, systemImage: "clock.arrow.circlepath")
    } description: {
      Text(model.emptyScanDescription)
        .multilineTextAlignment(.center)
        .frame(maxWidth: 380)
    } actions: {
      Button {
        model.selectedSection = .scan
        model.startPreviewScan()
      } label: {
        Label(model.scanActionTitle, systemImage: "viewfinder")
      }
      .buttonStyle(.borderedProminent)
      .disabled(!model.canScan)
    }
    .frame(maxWidth: .infinity, maxHeight: .infinity)
  }

  private var choosePrompt: some View {
    ContentUnavailableView {
      Label(.scanPreview, systemImage: "photo")
    } description: {
      Text(.historyChoosePrompt)
    }
    .frame(maxWidth: .infinity, maxHeight: .infinity)
  }
}

struct HistoryInspectorPanel: View {
  @ObservedObject var model: AppModel

  private var selectionBinding: Binding<UUID?> {
    Binding(
      get: { model.historySelection },
      set: { model.historySelection = $0 }
    )
  }

  var body: some View {
    VStack(spacing: 0) {
      if model.history.isEmpty {
        Text(.historyEmptyTitle)
          .font(.callout)
          .foregroundStyle(.secondary)
          .frame(maxWidth: .infinity, maxHeight: .infinity, alignment: .center)
      } else {
        List(selection: selectionBinding) {
          ForEach(model.history) { result in
            HistoryRow(result: result)
              .tag(result.id)
              .contextMenu {
                Button(role: .destructive) {
                  model.deleteHistory(result)
                } label: {
                  Label(.commonDelete, systemImage: "trash")
                }
              }
          }
        }
        .listStyle(.inset)
        .scrollContentBackground(.hidden)
        .contentMargins(.trailing, 12, for: .scrollContent)
        .frame(maxWidth: .infinity, maxHeight: .infinity)

        Divider()

        InspectorActionButtonsRow {
          Button(role: .destructive) {
            model.clearHistory()
          } label: {
            Text(.historyClear)
          }
          .buttonStyle(.bordered)
          .controlSize(.small)
        }
        .padding(.horizontal, 20)
        .padding(.vertical, 12)
      }
    }
    .frame(maxWidth: .infinity, maxHeight: .infinity, alignment: .topLeading)
  }
}

private struct HistoryPreviewPane: View {
  @ObservedObject var model: AppModel
  let result: ScanResult
  @Binding var zoom: CGFloat

  private var displayedImage: CGImage {
    model.previewShowsOriginal ? result.capture.rawImage : result.processedImage
  }

  private var displayedSummary: String {
    model.previewShowsOriginal ? result.rawPixelSummary : result.pixelSummary
  }

  var body: some View {
    ZoomableImageView(
      image: displayedImage,
      accessibilityLabel: String(localized: .scanPreview),
      accessibilityValue: displayedSummary,
      zoom: $zoom
    )
    .frame(maxWidth: .infinity, maxHeight: .infinity)
    .safeAreaInset(edge: .bottom, spacing: 0) {
      Color.clear
        .frame(height: PreviewGlassMetrics.dockReserveHeight)
    }
    .overlay(alignment: .bottom) {
      PreviewFloatingControls(
        items: makePreviewGlassStatusItems(
          for: result,
          showsOriginal: model.previewShowsOriginal
        ),
        zoom: $zoom,
        zoomEnabled: true,
        showsZoom: true,
        scanning: nil,
        isRendering: false
      )
      .padding(.horizontal, PreviewGlassMetrics.horizontalInset)
      .padding(.bottom, PreviewGlassMetrics.bottomInset)
    }
  }
}

private struct HistoryRow: View {
  let result: ScanResult

  var body: some View {
    HStack(spacing: 10) {
      Image(decorative: result.processedThumbnail, scale: 1)
        .resizable()
        .interpolation(.medium)
        .aspectRatio(contentMode: .fill)
        .frame(width: 64, height: 48)
        .clipped()
        .background(Color(nsColor: .controlBackgroundColor))
        .clipShape(RoundedRectangle(cornerRadius: 5, style: .continuous))
        .overlay {
          RoundedRectangle(cornerRadius: 5, style: .continuous)
            .strokeBorder(Color(nsColor: .separatorColor), lineWidth: 0.5)
        }
        .accessibilityHidden(true)

      VStack(alignment: .leading, spacing: 3) {
        Text(result.configuration.summary)
          .font(.callout.weight(.medium))
          .lineLimit(2)
        Text(result.pixelSummary)
          .font(.caption)
          .foregroundStyle(.secondary)
          .lineLimit(1)
        HStack(spacing: 6) {
          Text(result.recipe.shortDescription)
          Spacer(minLength: 0)
          Text(result.createdAt, format: .dateTime.hour().minute().second())
        }
        .font(.caption2)
        .foregroundStyle(.tertiary)
        .lineLimit(1)
      }
      Spacer(minLength: 0)
    }
    .padding(.vertical, 4)
    .accessibilityElement(children: .combine)
    .accessibilityLabel("\(result.configuration.summary), \(result.pixelSummary)")
  }
}
