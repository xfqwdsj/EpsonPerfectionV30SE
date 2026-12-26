import AppKit
import SwiftUI

@main
struct V30ScanApp: App {
  @StateObject private var model = AppModel()

  var body: some Scene {
    Window(.appName, id: "scanner") {
      ContentView(model: model)
        .frame(minWidth: 1120, minHeight: 720)
        .onAppear {
          NSApp.activate(ignoringOtherApps: true)
        }
    }
    .defaultSize(width: 1220, height: 820)
    .windowResizability(.contentMinSize)
    .commands {
      V30ScanCommands(model: model)
    }

    Settings {
      SettingsView(model: model)
    }
  }
}

struct V30ScanCommands: Commands {
  @ObservedObject var model: AppModel

  var body: some Commands {
    CommandGroup(after: .sidebar) {
      Button(.sidebarToggle) {
        model.isSidebarPresented.toggle()
      }
      .keyboardShortcut("s", modifiers: [.control, .command])

      if model.selectedSection.supportsInspector {
        Button(
          model.isInspectorPresented
            ? String(localized: .inspectorHide)
            : String(localized: .inspectorShow)
        ) {
          model.isInspectorPresented.toggle()
        }
        .keyboardShortcut("i", modifiers: [.control, .command])
      }
    }

    CommandGroup(replacing: .newItem) {
      Button(.menuNewScan) {
        model.prepareNewScan()
      }
      .keyboardShortcut("n", modifiers: .command)
    }

    CommandMenu(.commonScan) {
      Button(model.scanActionTitle) {
        model.startPreviewScan()
      }
      .keyboardShortcut("r", modifiers: .command)
      .disabled(!model.canScan)

      Button(.scanActionCancel) {
        model.cancelScan()
      }
      .keyboardShortcut(.escape, modifiers: [])
      .disabled(!model.isScanning)

      Divider()

      Button(.exportPng) {
        model.exportCurrentScan()
      }
      .keyboardShortcut("e", modifiers: .command)
      .disabled(model.currentResult == nil || model.isRendering)

      Button(.exportRaw) {
        model.exportRawScan()
      }
      .keyboardShortcut("e", modifiers: [.command, .shift])
      .disabled(model.currentResult == nil)

      Button(.firmwareChoose) {
        model.chooseFirmware()
      }
      .disabled(model.isScanning || model.backend != .device)
    }
  }
}
