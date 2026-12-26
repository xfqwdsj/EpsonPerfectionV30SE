import SwiftUI

struct SidebarView: View {
  @ObservedObject var model: AppModel

  var body: some View {
    VStack(spacing: 0) {
      List(selection: $model.selectedSection) {
        Section(.sidebarWorkspace) {
          ForEach(SidebarSection.allCases) { section in
            HStack(spacing: 8) {
              Label(section.title, systemImage: section.systemImage)
              Spacer(minLength: 0)
              if section == .history, !model.history.isEmpty {
                Text(model.history.count, format: .number)
                  .font(.caption2.weight(.medium))
                  .foregroundStyle(.secondary)
                  .monospacedDigit()
              }
            }
            .tag(section)
            .accessibilityLabel(section.title)
          }
        }
      }
      .listStyle(.sidebar)

      Divider()

      SidebarDeviceStatus(model: model)
    }
  }
}

private struct SidebarDeviceStatus: View {
  @ObservedObject var model: AppModel

  var body: some View {
    VStack(alignment: .leading, spacing: 4) {
      Text(model.deviceInfo.name)
        .font(.callout.weight(.semibold))
        .lineLimit(2)
      InspectorStatusValue(
        text: model.connectionStatusText,
        tint: connectionStatusTint(backend: model.backend, state: model.connectionState)
      )
      .font(.caption)
      .frame(maxWidth: .infinity, alignment: .leading)
    }
    .padding(.horizontal, 12)
    .padding(.vertical, 10)
    .frame(maxWidth: .infinity, alignment: .leading)
    .accessibilityElement(children: .combine)
    .accessibilityLabel("\(model.deviceInfo.name), \(model.connectionStatusText)")
  }
}
