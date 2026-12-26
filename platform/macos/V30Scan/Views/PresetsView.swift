import SwiftUI

struct PresetsView: View {
  @ObservedObject var model: AppModel
  @State private var newPresetName = ""

  private var trimmedPresetName: String {
    newPresetName.trimmingCharacters(in: .whitespacesAndNewlines)
  }

  var body: some View {
    Form {
      if !model.userPresets.isEmpty {
        Section(.presetUserTitle) {
          ForEach(model.userPresets) { preset in
            PresetRow(
              title: preset.name,
              subtitle: String(localized: .presetUserSubtitle),
              systemImage: "person.crop.circle.badge.checkmark",
              configuration: preset.configuration,
              recipe: preset.recipe,
              onApply: { model.apply(preset) },
              onDelete: { model.deleteUserPreset(preset) }
            )
          }
        }
      }

      Section(.presetBuiltinTitle) {
        ForEach(ScanPreset.builtIn) { preset in
          PresetRow(
            title: preset.title,
            subtitle: preset.subtitle,
            systemImage: preset.systemImage,
            configuration: preset.configuration,
            recipe: preset.recipe,
            onApply: { model.apply(preset) },
            onDelete: nil
          )
        }
      }
    }
    .formStyle(.grouped)
    .scrollContentBackground(.hidden)
    .contentMargins(.trailing, 12, for: .scrollContent)
    .frame(maxWidth: .infinity, maxHeight: .infinity, alignment: .topLeading)
    .background(Color(nsColor: .windowBackgroundColor))
    .sheet(isPresented: $model.showingSavePreset) {
      SavePresetSheet(
        name: $newPresetName,
        onSave: {
          model.saveUserPreset(named: trimmedPresetName)
          newPresetName = ""
          model.showingSavePreset = false
        },
        onCancel: {
          newPresetName = ""
          model.showingSavePreset = false
        }
      )
    }
    .onChange(of: model.showingSavePreset) { _, isPresented in
      if isPresented {
        newPresetName = ""
      }
    }
  }
}

private struct PresetRow: View {
  let title: String
  let subtitle: String
  let systemImage: String
  let configuration: ScanConfiguration
  let recipe: EditRecipe
  let onApply: () -> Void
  let onDelete: (() -> Void)?

  var body: some View {
    HStack(alignment: .top, spacing: 12) {
      Image(systemName: systemImage)
        .symbolRenderingMode(.hierarchical)
        .font(.title3)
        .foregroundStyle(.secondary)
        .frame(width: 24, height: 24)
        .accessibilityHidden(true)

      VStack(alignment: .leading, spacing: 3) {
        Text(title)
          .font(.headline)
        Text(subtitle)
          .font(.callout)
          .foregroundStyle(.secondary)
          .fixedSize(horizontal: false, vertical: true)
        Text(configuration.summary)
          .font(.caption)
          .foregroundStyle(.secondary)
          .fixedSize(horizontal: false, vertical: true)
        Text(recipe.shortDescription)
          .font(.caption)
          .foregroundStyle(.secondary)
        Text(recipe.outputSummary(for: configuration))
          .font(.caption)
          .foregroundStyle(.secondary)
          .fixedSize(horizontal: false, vertical: true)
      }
      .frame(maxWidth: .infinity, alignment: .leading)

      HStack(spacing: 6) {
        if let onDelete {
          Button(role: .destructive, action: onDelete) {
            Image(systemName: "trash")
          }
          .buttonStyle(.borderless)
          .help(.presetDeleteNamed(title))
          .accessibilityLabel(.presetDeleteNamed(title))
        }

        Button(.presetsUse, action: onApply)
          .buttonStyle(.bordered)
          .controlSize(.small)
          .help(.presetUseNamed(title))
          .accessibilityLabel(.presetUseNamed(title))
      }
      .fixedSize()
    }
    .padding(.vertical, 4)
  }
}

private struct SavePresetSheet: View {
  @Binding var name: String
  let onSave: () -> Void
  let onCancel: () -> Void

  private var canSave: Bool {
    !name.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty
  }

  var body: some View {
    VStack(alignment: .leading, spacing: 16) {
      VStack(alignment: .leading, spacing: 4) {
        Text(.presetSave)
          .font(.title3.weight(.semibold))
        Text(.presetSaveHelp)
          .font(.callout)
          .foregroundStyle(.secondary)
          .fixedSize(horizontal: false, vertical: true)
      }

      TextField(String(localized: .presetNamePlaceholder), text: $name)
        .textFieldStyle(.roundedBorder)

      HStack {
        Spacer()
        Button(.commonCancel, action: onCancel)
          .keyboardShortcut(.cancelAction)
        Button(.presetSave, action: onSave)
          .keyboardShortcut(.defaultAction)
          .disabled(!canSave)
      }
    }
    .padding(20)
    .frame(width: 380)
  }
}
