import AppKit
import SwiftUI

struct ContentView: View {
  @ObservedObject var model: AppModel

  var body: some View {
    WorkspaceSplit(model: model)
      .ignoresSafeArea(.container, edges: .top)
      .frame(maxWidth: .infinity, maxHeight: .infinity)
      .alert(item: $model.alert) { alert in
        Alert(
          title: Text(alert.title),
          message: Text(alert.message),
          dismissButton: .default(Text(.commonOk))
        )
      }
      .sheet(isPresented: $model.showingPaperManager) {
        PaperManagerView(model: model)
      }
  }
}

private struct WorkspaceDetail: View {
  @ObservedObject var model: AppModel

  var body: some View {
    switch model.selectedSection {
    case .scan:
      ScanWorkspaceView(model: model)
    case .presets:
      PresetsView(model: model)
    case .history:
      HistoryView(model: model)
    case .diagnostics:
      DiagnosticsView(model: model)
    }
  }
}

private struct WorkspaceInspector: View {
  @ObservedObject var model: AppModel

  var body: some View {
    switch model.selectedSection {
    case .history:
      HistoryInspectorPanel(model: model)
    case .scan:
      ScanInspectorPanel(model: model)
    case .presets, .diagnostics:
      EmptyView()
    }
  }
}

private final class WorkspaceSplitController: NSSplitViewController, NSToolbarDelegate {
  private enum ID {
    static let source = NSToolbarItem.Identifier("source")
    static let inspector = NSToolbarItem.Identifier("inspector")
    static let scan = NSToolbarItem.Identifier("scan")
    static let savePreset = NSToolbarItem.Identifier("savePreset")
    static let export = NSToolbarItem.Identifier("export")
    static let delete = NSToolbarItem.Identifier("delete")
  }

  private let toolbar = NSToolbar(identifier: "Workspace")
  private var model: AppModel?
  private var processed: NSMenuItem?

  override func viewDidAppear() {
    super.viewDidAppear()
    guard let window = view.window, window.toolbar !== toolbar else { return }
    toolbar.delegate = self
    toolbar.displayMode = .iconOnly
    toolbar.centeredItemIdentifiers = [ID.source]
    window.toolbar = toolbar
    refresh()
  }

  private var identifiers: [NSToolbarItem.Identifier] {
    var ids: [NSToolbarItem.Identifier] = [
      .toggleSidebar, .sidebarTrackingSeparator, .flexibleSpace,
    ]
    guard let model else { return ids }
    let hasImage = model.previewResultForToolbar != nil
    if hasImage { ids += [ID.source, .flexibleSpace] }
    ids.append(ID.scan)
    if hasImage { ids.append(ID.export) }
    if model.selectedSection == .presets { ids.append(ID.savePreset) }
    if model.selectedSection == .history && model.displayedHistoryResult != nil {
      ids.append(ID.delete)
    }
    if model.selectedSection.supportsInspector {
      ids += [.inspectorTrackingSeparator, .flexibleSpace, ID.inspector]
    }
    return ids
  }

  func toolbarDefaultItemIdentifiers(_ toolbar: NSToolbar) -> [NSToolbarItem.Identifier] {
    identifiers
  }

  func toolbarAllowedItemIdentifiers(_ toolbar: NSToolbar) -> [NSToolbarItem.Identifier] {
    [
      .toggleSidebar, .sidebarTrackingSeparator, .flexibleSpace, ID.source, ID.scan, ID.savePreset,
      ID.export, ID.delete, .inspectorTrackingSeparator, ID.inspector,
    ]
  }

  func toolbar(
    _ toolbar: NSToolbar, itemForItemIdentifier id: NSToolbarItem.Identifier,
    willBeInsertedIntoToolbar flag: Bool
  ) -> NSToolbarItem? {
    let item: NSToolbarItem
    switch id {
    case ID.source:
      item = NSToolbarItem(itemIdentifier: id)
      item.label = String(localized: .previewImageSource)
      let control = NSSegmentedControl(
        labels: [String(localized: .previewProcessed), String(localized: .previewRaw)],
        trackingMode: .selectOne, target: self, action: #selector(selectSource))
      control.setAccessibilityLabel(item.label)
      item.view = control
    case ID.export:
      let button = NSMenuToolbarItem(itemIdentifier: id)
      button.label = String(localized: .exportMenu)
      button.image = NSImage(
        systemSymbolName: "square.and.arrow.up", accessibilityDescription: button.label)
      let menu = NSMenu()
      menu.autoenablesItems = false
      processed = menu.addItem(
        withTitle: String(localized: .exportProcessed), action: #selector(exportImage),
        keyEquivalent: "")
      processed?.target = self
      processed?.image = NSImage(systemSymbolName: "photo", accessibilityDescription: nil)
      menu.addItem(.separator())
      let raw = menu.addItem(
        withTitle: String(localized: .exportRaw), action: #selector(exportRaw), keyEquivalent: "")
      raw.target = self
      raw.image = NSImage(systemSymbolName: "camera.aperture", accessibilityDescription: nil)
      button.menu = menu
      item = button
    case ID.inspector:
      item = NSToolbarItem(itemIdentifier: id)
      item.label = String(localized: .inspectorTitle)
      item.image = NSImage(
        systemSymbolName: "sidebar.trailing", accessibilityDescription: item.label)
      item.target = self
      item.action = #selector(toggleWorkspaceInspector)
    case ID.scan, ID.delete, ID.savePreset:
      item = NSToolbarItem(itemIdentifier: id)
      item.target = self
      if id == ID.delete {
        item.label = String(localized: .historyDeleteCurrent)
        item.action = #selector(deleteCurrent)
        item.image = NSImage(systemSymbolName: "trash", accessibilityDescription: item.label)
      } else if id == ID.savePreset {
        item.label = String(localized: .presetSave)
        item.action = #selector(savePreset)
        item.image = NSImage(systemSymbolName: "plus", accessibilityDescription: item.label)
      } else {
        item.action = #selector(scan)
      }
    default: return nil
    }
    item.autovalidates = false
    item.toolTip = item.label
    return item
  }

  func update(_ model: AppModel) {
    self.model = model
    guard toolbar.delegate != nil else { return }
    DispatchQueue.main.async { [weak self] in self?.refresh() }
  }

  private func refresh() {
    guard let model else { return }
    for change in identifiers.difference(from: toolbar.items.map(\.itemIdentifier)) {
      switch change {
      case .remove(let index, _, _):
        toolbar.removeItem(at: index)
      case .insert(let index, let id, _):
        toolbar.insertItem(withItemIdentifier: id, at: index)
      }
    }
    processed?.isEnabled = !model.isRendering
    for item in toolbar.items {
      switch item.itemIdentifier {
      case .toggleSidebar:
        item.target = self
        item.action = #selector(toggleWorkspaceSidebar)
      case ID.inspector:
        item.toolTip =
          model.isInspectorPresented
          ? String(localized: .inspectorHide)
          : String(localized: .inspectorShow)
      case ID.source:
        let picker = item.view as? NSSegmentedControl
        picker?.selectedSegment = model.previewShowsOriginal ? 1 : 0
        picker?.isEnabled = !model.isCropEditing
      case ID.scan:
        let title = model.isScanning ? String(localized: .scanActionCancel) : model.scanActionTitle
        if item.label != title {
          item.label = title
          item.toolTip = title
          item.image = NSImage(
            systemSymbolName: model.isScanning ? "stop.circle" : "viewfinder",
            accessibilityDescription: title)
        }
        item.isEnabled = model.isScanning || model.canScan
      case ID.savePreset:
        item.isEnabled = !model.isScanning
      default: break
      }
    }
  }

  @objc private func toggleWorkspaceSidebar() { model?.isSidebarPresented.toggle() }
  @objc private func toggleWorkspaceInspector() { model?.isInspectorPresented.toggle() }
  @objc private func selectSource(_ sender: NSSegmentedControl) {
    model?.previewShowsOriginal = sender.selectedSegment == 1
  }
  @objc private func exportImage() { model?.exportCurrentScan() }
  @objc private func exportRaw() { model?.exportRawScan() }
  @objc private func deleteCurrent() {
    if let result = model?.displayedHistoryResult { model?.deleteHistory(result) }
  }
  @objc private func savePreset() { model?.showingSavePreset = true }
  @objc private func scan() {
    guard let model else { return }
    if model.isScanning { model.cancelScan() } else { model.startPreviewScan() }
  }
}

private struct WorkspaceSplit: NSViewControllerRepresentable {
  @ObservedObject var model: AppModel

  final class Coordinator {
    var observations: [NSKeyValueObservation] = []
  }

  func makeCoordinator() -> Coordinator { Coordinator() }

  func makeNSViewController(context: Context) -> WorkspaceSplitController {
    let controller = WorkspaceSplitController()
    controller.splitView.isVertical = true
    controller.splitView.dividerStyle = .thin

    let sidebar = NSSplitViewItem(
      sidebarWithViewController: host(SidebarView(model: model), width: 230))
    sidebar.minimumThickness = 205
    sidebar.maximumThickness = 265
    sidebar.isCollapsed = !model.isSidebarPresented

    let detail = NSSplitViewItem(viewController: host(WorkspaceDetail(model: model), width: 650))
    detail.holdingPriority = .defaultLow
    if #available(macOS 26, *) {
      detail.automaticallyAdjustsSafeAreaInsets = true
    }

    let inspector = NSSplitViewItem(
      inspectorWithViewController: host(WorkspaceInspector(model: model), width: 340))
    inspector.minimumThickness = 300
    inspector.maximumThickness = 400
    inspector.isCollapsed = !showsInspector

    for item in [sidebar, inspector] {
      item.collapseBehavior = .preferResizingSiblingsWithFixedSplitView
      item.canCollapseFromWindowResize = false
    }
    controller.splitViewItems = [sidebar, detail, inspector]
    // Divider gestures also change the native collapse state.
    context.coordinator.observations = [
      sidebar.observe(\.isCollapsed, options: [.new]) { [weak model] _, change in
        guard let collapsed = change.newValue else { return }
        let visible = !collapsed
        Task { @MainActor [weak model] in
          guard let model else { return }
          if model.isSidebarPresented != visible {
            model.isSidebarPresented = visible
          }
        }
      },
      inspector.observe(\.isCollapsed, options: [.new]) { [weak model] _, change in
        guard let collapsed = change.newValue else { return }
        let visible = !collapsed
        Task { @MainActor [weak model] in
          guard let model else { return }
          if model.selectedSection.supportsInspector && model.isInspectorPresented != visible {
            model.isInspectorPresented = visible
          }
        }
      },
    ]
    return controller
  }

  private var showsInspector: Bool {
    model.selectedSection.supportsInspector && model.isInspectorPresented
  }

  private func host<V: View>(_ view: V, width: CGFloat) -> NSHostingController<V> {
    let host = NSHostingController(rootView: view)
    // Only the split view allocates column widths, independent of the current page.
    host.sizingOptions = []
    host.view.setFrameSize(NSSize(width: width, height: 720))
    return host
  }

  func sizeThatFits(
    _ proposal: ProposedViewSize,
    nsViewController _: WorkspaceSplitController,
    context _: Context
  ) -> CGSize? {
    // Divider drags change AppKit's fitting width; the host must keep the window-sized proposal.
    guard let width = proposal.width, let height = proposal.height else {
      return nil
    }
    return CGSize(width: width, height: height)
  }

  func updateNSViewController(_ controller: WorkspaceSplitController, context: Context) {
    controller.update(model)
    let items = controller.splitViewItems
    if items[0].isCollapsed == model.isSidebarPresented {
      items[0].animator().isCollapsed = !model.isSidebarPresented
    }
    if items[2].isCollapsed == showsInspector {
      items[2].animator().isCollapsed = !showsInspector
    }
  }
}
