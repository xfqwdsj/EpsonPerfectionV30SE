import SwiftUI

struct SettingsView: View {
  @ObservedObject var model: AppModel

  private var appVersion: String {
    Bundle.main.object(forInfoDictionaryKey: "CFBundleShortVersionString") as? String ?? ""
  }

  private var backendBinding: Binding<ScanBackend> {
    Binding(
      get: { model.backend },
      set: { model.setBackend($0) }
    )
  }

  private var processingBackendBinding: Binding<ImageProcessingBackend> {
    Binding(
      get: { model.processingBackend },
      set: { model.setProcessingBackend($0) }
    )
  }

  var body: some View {
    Form {
      Section {
        if model.availableBackends.count > 1 {
          InspectorPickerRow(
            .commonBackend,
            selection: backendBinding,
            style: .menu,
            description: model.connectionDetailText
          ) {
            ForEach(model.availableBackends) { backend in
              Text(backend.title).tag(backend)
            }
          }
          .disabled(model.isScanning)
        } else {
          InspectorInfoRow(
            label: .commonBackend,
            value: model.backendTitle,
            description: model.connectionDetailText
          )
        }
      } header: {
        Text(.commonDevice)
      }

      Section {
        LabeledContent(String(localized: .paperSectionCustom)) {
          Text(model.customPapers.count, format: .number)
            .foregroundStyle(.secondary)
        }
        LabeledContent(String(localized: .paperSectionSystem)) {
          Text(model.systemPapers.count, format: .number)
            .foregroundStyle(.secondary)
        }
        Button(.paperManage) {
          model.showingPaperManager = true
        }
        Button(.paperManagerRefreshSystem) {
          model.refreshSystemPapers()
        }
      } header: {
        Text(.settingsPapers)
      } footer: {
        InspectorFooterText(.settingsPapersHelp)
      }

      Section {
        InspectorPickerRow(
          .settingsProcessingBackend,
          selection: processingBackendBinding,
          style: .menu,
          description: String(localized: .settingsProcessingBackendHelp)
        ) {
          ForEach(ImageProcessingBackend.allCases) { backend in
            Text(backend.title).tag(backend)
          }
        }
        .disabled(model.isScanning)
      } header: {
        Text(.settingsProcessing)
      }

      Section {
        InspectorToggleRow(
          title: .settingsRememberHistory,
          isOn: $model.rememberHistory,
          description: String(localized: .settingsRememberHistoryHelp)
        )
      } header: {
        Text(.settingsSession)
      } footer: {
        InspectorFooterText(.settingsPersistenceHelp)
      }

      Section {
        LabeledContent(String(localized: .settingsVersion)) {
          Text(verbatim: appVersion)
            .foregroundStyle(.secondary)
        }
        LabeledContent(String(localized: .commonBackend)) {
          Text(model.backendTitle)
            .foregroundStyle(.secondary)
        }
        LabeledContent(String(localized: .settingsCmakeIntegration)) {
          Text(.settingsMacOSPresets)
            .foregroundStyle(.secondary)
        }
      } header: {
        Text(.settingsAbout)
      } footer: {
        InspectorFooterText(.settingsBuiltWith)
      }
    }
    .formStyle(.grouped)
    .frame(width: 480, height: 560)
  }
}
