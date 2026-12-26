import AppKit
import SwiftUI

struct DiagnosticsView: View {
  @ObservedObject var model: AppModel
  @State private var copied = false

  private var devices: [ScannerUSBDevice] {
    if !model.usbDevices.isEmpty {
      return model.usbDevices
    }
    if case .connected(let device) = model.connectionState {
      return [device]
    }
    return []
  }

  var body: some View {
    Form {
      coreSection
      transportSection
      identitySection
      hardwareSection
      firmwareSection
      integrationSection
      copySection
    }
    .formStyle(.grouped)
    .scrollContentBackground(.hidden)
    .contentMargins(.trailing, 12, for: .scrollContent)
    .frame(maxWidth: .infinity, maxHeight: .infinity, alignment: .topLeading)
    .background(Color(nsColor: .windowBackgroundColor))
  }

  private var coreSection: some View {
    Section {
      InspectorInfoRow(label: .commonBackend, value: model.backendDiagnosticsTitle)
      InspectorInfoRow(
        label: .diagnosticsTransport,
        value: model.backend == .device ? "libusb-1.0" : "in-memory"
      )
      InspectorInfoRow(
        label: .diagnosticsExpectedShaLabel,
        value: model.deviceInfo.firmwareSHA256.isEmpty ? "—" : model.deviceInfo.firmwareSHA256,
        monospaced: true
      )
      InspectorInfoRow(
        label: .diagnosticsProcessingConfigured,
        value: model.processingBackend.title
      )
      InspectorInfoRow(
        label: .diagnosticsProcessingLastUsed,
        value: model.lastProcessingBackend?.title ?? "—"
      )
      InspectorInfoRow(
        label: .diagnosticsProcessingMetal,
        value: model.metalProcessingAvailable
          ? String(localized: .diagnosticsAvailable)
          : String(localized: .diagnosticsUnavailable)
      )
    } header: {
      Text(.diagnosticsScannerCore)
    }
  }

  private var transportSection: some View {
    Section {
      ForEach(model.backendStatuses) { status in
        LabeledContent(status.backend.title) {
          Text(
            status.available
              ? String(localized: .diagnosticsAvailable)
              : String(localized: .diagnosticsUnavailable)
          )
          .foregroundStyle(.secondary)
        }
      }
    } header: {
      Text(.diagnosticsTransport)
    }
  }

  private var identitySection: some View {
    Section {
      InspectorInfoRow(label: .commonScanner, value: model.deviceInfo.name)
      InspectorInfoRow(
        label: .diagnosticsVendorId,
        value: String(format: "0x%04X", model.deviceInfo.vendorID),
        monospaced: true
      )
      InspectorInfoRow(
        label: .diagnosticsProductId,
        value: String(format: "0x%04X", model.deviceInfo.productID),
        monospaced: true
      )
      InspectorInfoRow(
        label: .diagnosticsModelId,
        value: String(format: "0x%04X", model.deviceInfo.modelID),
        monospaced: true
      )
    } header: {
      Text(.diagnosticsDeviceIdentity)
    }
  }

  private var hardwareSection: some View {
    Section {
      LabeledContent {
        InspectorStatusValue(
          text: model.connectionStatusText,
          tint: connectionStatusTint(backend: model.backend, state: model.connectionState)
        )
      } label: {
        InspectorRowLabel(
          title: .commonStatus,
          description: model.backend == .device && !model.connectionState.isConnected
            ? model.connectionDiagnosticText
            : nil
        )
      }
      .inspectorAccessibilityHint(
        model.backend == .device && !model.connectionState.isConnected
          ? model.connectionDiagnosticText
          : nil
      )

      if model.backend == .device {
        if devices.count > 1 {
          InspectorInfoRow(
            label: .diagnosticsAvailableDevices,
            value: String(localized: .diagnosticsDeviceCount(Int32(devices.count))),
            selectable: false
          )
          ForEach(Array(devices.enumerated()), id: \.element.id) { index, device in
            InspectorInfoRow(
              label: .diagnosticsDeviceEntry(Int32(index + 1)),
              value: deviceSummary(device),
              selectable: false
            )
          }
        } else if let device = devices.first {
          InspectorInfoRow(
            label: .diagnosticsUsbLocation,
            value: device.locationSummary,
            selectable: false
          )
          InspectorInfoRow(
            label: .diagnosticsSerialNumber,
            value: device.serial.isEmpty ? "—" : device.serial,
            selectable: false
          )
        }
      }
    } header: {
      Text(.diagnosticsHardwareDriver)
    } footer: {
      hardwareFooter
    }
  }

  @ViewBuilder
  private var hardwareFooter: some View {
    if model.backend == .mock {
      InspectorFooterText(.diagnosticsMockDescription)
    } else if devices.count > 1 {
      InspectorFooterText(.diagnosticsMultipleDevicesNote)
    }
  }

  private func deviceSummary(_ device: ScannerUSBDevice) -> String {
    var parts = [device.locationSummary]
    if !device.serial.isEmpty {
      parts.append(device.serial)
    }
    return parts.joined(separator: ", ")
  }

  private var firmwareSection: some View {
    Section {
      InspectorInfoRow(
        label: .firmwareFile,
        value: model.firmwareName ?? String(localized: .firmwareNotSelected)
      )
      InspectorInfoRow(
        label: .firmwareLocation,
        value: model.firmwareLocation ?? String(localized: .firmwareNotSelected),
        monospaced: true
      )
      InspectorInfoRow(
        label: .diagnosticsSelectedShaLabel,
        value: model.firmwareSHA256 ?? "—",
        monospaced: true
      )
    } header: {
      Text(.firmwareTitle)
    } footer: {
      firmwareValidationView
    }
  }

  @ViewBuilder
  private var firmwareValidationView: some View {
    switch model.firmwareValidation {
    case .none:
      InspectorFooterText(.firmwareChooseHint)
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

  private var integrationSection: some View {
    Section {
      InspectorInfoRow(
        label: .settingsCmakeIntegration,
        value: String(localized: .settingsMacOSPresets),
        selectable: false,
        description: String(localized: .diagnosticsCmakeDescription)
      )
    }
  }

  private var copySection: some View {
    Section {
      HStack(spacing: 0) {
        Button {
          model.copyDiagnostics()
          copied = true
          DispatchQueue.main.asyncAfter(deadline: .now() + 1.5) {
            copied = false
          }
        } label: {
          Label(
            copied ? String(localized: .commonCopied) : String(localized: .diagnosticsCopy),
            systemImage: copied ? "checkmark" : "doc.on.doc"
          )
        }
        .buttonStyle(.bordered)
        Spacer(minLength: 0)
      }
    }
  }
}
