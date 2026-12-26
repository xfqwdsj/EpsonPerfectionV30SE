import ApplicationServices
import Foundation

enum AppPaths {
  static var applicationSupportDirectory: URL {
    let base =
      FileManager.default.urls(for: .applicationSupportDirectory, in: .userDomainMask).first
      ?? URL(fileURLWithPath: NSHomeDirectory()).appendingPathComponent(
        "Library/Application Support")
    return base.appendingPathComponent("V30Scan", isDirectory: true)
  }

  static var settingsURL: URL {
    applicationSupportDirectory.appendingPathComponent("settings.json")
  }

  static var presetsURL: URL {
    applicationSupportDirectory.appendingPathComponent("presets.json")
  }

  static var customPapersURL: URL {
    applicationSupportDirectory.appendingPathComponent("custom-papers.v30")
  }
}

enum PaperStore {
  private static let magic = "V30Scan-CustomPapers-1"

  static func loadCustomPapers() -> [PaperSpec] {
    guard let text = try? String(contentsOf: AppPaths.customPapersURL, encoding: .utf8) else {
      return []
    }
    return parseCustomPapers(text)
  }

  static func parseCustomPapers(_ text: String) -> [PaperSpec] {
    let lines = text.split(whereSeparator: \.isNewline)
    guard lines.first.map(String.init)?.trimmingCharacters(in: .whitespacesAndNewlines) == magic
    else {
      return []
    }
    return lines.dropFirst().compactMap { line in
      let fields = line.split(separator: "\t", omittingEmptySubsequences: false).map {
        String($0).trimmingCharacters(in: .whitespacesAndNewlines)
      }
      guard fields.count == 4,
        let width = Double(fields[2]),
        let height = Double(fields[3])
      else {
        return nil
      }
      let paper = PaperSpec(
        id: fields[0],
        name: fields[1],
        widthInches: width,
        heightInches: height,
        source: .custom
      )
      return paper.validationMessage == nil ? paper : nil
    }
  }

  static func saveCustomPapers(_ papers: [PaperSpec]) throws {
    try FileManager.default.createDirectory(
      at: AppPaths.applicationSupportDirectory,
      withIntermediateDirectories: true
    )
    let data = Data(serializeCustomPapers(papers).utf8)
    try data.write(to: AppPaths.customPapersURL, options: .atomic)
  }

  static func serializeCustomPapers(_ papers: [PaperSpec]) -> String {
    var lines = [magic]
    for paper in papers where paper.validationMessage == nil {
      let safeID = sanitize(paper.id)
      let safeName = sanitize(paper.name)
      lines.append(
        "\(safeID)\t\(safeName)\t\(serializeCoordinate(paper.widthInches))\t\(serializeCoordinate(paper.heightInches))"
      )
    }
    return lines.joined(separator: "\n") + "\n"
  }

  /// Uses Swift's locale-independent shortest round-trip representation for persisted dimensions.
  private static func serializeCoordinate(_ value: Double) -> String {
    String(value)
  }

  private static func sanitize(_ text: String) -> String {
    text.replacingOccurrences(of: "\t", with: " ")
      .replacingOccurrences(of: "\n", with: " ")
      .replacingOccurrences(of: "\r", with: " ")
      .trimmingCharacters(in: .whitespacesAndNewlines)
  }
}

enum SystemPaperProvider {
  /// Enumerates paper sizes from macOS PrintCore for the default printer, if one exists.
  static func load() -> [PaperSpec] {
    var printerList: Unmanaged<CFArray>?
    guard PMServerCreatePrinterList(nil, &printerList) == noErr,
      let printerList,
      let printers = printerList.takeRetainedValue() as? [PMPrinter],
      let printer = printers.first(where: { PMPrinterIsDefault($0) }) ?? printers.first
    else {
      return []
    }
    var paperList: Unmanaged<CFArray>?
    guard PMPrinterGetPaperList(printer, &paperList) == noErr,
      let paperList,
      let papers = paperList.takeRetainedValue() as? [PMPaper]
    else {
      return []
    }

    var result: [PaperSpec] = []
    var seen = Set<String>()
    for paper in papers {
      var widthPoints = 0.0
      var heightPoints = 0.0
      guard PMPaperGetWidth(paper, &widthPoints) == noErr,
        PMPaperGetHeight(paper, &heightPoints) == noErr,
        widthPoints > 0.0,
        heightPoints > 0.0
      else {
        continue
      }
      var name: String?
      var localized: Unmanaged<CFString>?
      if PMPaperCreateLocalizedName(paper, printer, &localized) == noErr,
        let localized
      {
        name = localized.takeRetainedValue() as String
      }
      var paperID: String?
      var identifier: Unmanaged<CFString>?
      if PMPaperGetID(paper, &identifier) == noErr, let identifier {
        paperID = identifier.takeUnretainedValue() as String
      }
      let resolvedName = (name?.isEmpty == false ? name : nil) ?? paperID ?? ""
      guard !resolvedName.isEmpty else { continue }
      let resolvedID = (paperID?.isEmpty == false ? paperID : nil) ?? resolvedName
      let sanitizedID = "system:" + resolvedID
      guard seen.insert(sanitizedID).inserted else { continue }
      let candidate = PaperSpec(
        id: sanitizedID,
        name: resolvedName,
        widthInches: widthPoints / 72.0,
        heightInches: heightPoints / 72.0,
        source: .system
      )
      if candidate.validationMessage == nil {
        result.append(candidate)
      }
    }
    return result.sorted { lhs, rhs in
      if lhs.name.localizedCaseInsensitiveCompare(rhs.name) == .orderedSame {
        return lhs.widthInches < rhs.widthInches
      }
      return lhs.name.localizedCaseInsensitiveCompare(rhs.name) == .orderedAscending
    }
  }
}

enum AppPersistence {
  static func loadSettings() -> PersistedSettings {
    guard let data = try? Data(contentsOf: AppPaths.settingsURL),
      let settings = try? JSONDecoder().decode(PersistedSettings.self, from: data)
    else {
      return PersistedSettings()
    }
    return settings
  }

  static func saveSettings(_ settings: PersistedSettings) {
    guard let data = try? JSONEncoder().encode(settings) else { return }
    try? FileManager.default.createDirectory(
      at: AppPaths.applicationSupportDirectory,
      withIntermediateDirectories: true
    )
    try? data.write(to: AppPaths.settingsURL, options: .atomic)
  }

  static func loadUserPresets() -> [UserPreset] {
    guard let data = try? Data(contentsOf: AppPaths.presetsURL),
      let presets = try? JSONDecoder().decode([UserPreset].self, from: data)
    else {
      return []
    }
    return presets
  }

  static func saveUserPresets(_ presets: [UserPreset]) {
    guard let data = try? JSONEncoder().encode(presets) else { return }
    try? FileManager.default.createDirectory(
      at: AppPaths.applicationSupportDirectory,
      withIntermediateDirectories: true
    )
    try? data.write(to: AppPaths.presetsURL, options: .atomic)
  }
}
