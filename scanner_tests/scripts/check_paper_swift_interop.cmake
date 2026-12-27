if(NOT DEFINED TEST_EXE OR NOT EXISTS "${TEST_EXE}")
    message(FATAL_ERROR "scanner_paper_fixture executable is missing: ${TEST_EXE}")
endif()
if(NOT DEFINED PROJECT_ROOT OR NOT EXISTS "${PROJECT_ROOT}/platform/macos/V30Scan/PaperSupport.swift")
    message(FATAL_ERROR "PROJECT_ROOT is invalid: ${PROJECT_ROOT}")
endif()
if(NOT DEFINED XCRUN OR XCRUN STREQUAL "")
    message(FATAL_ERROR "XCRUN is required")
endif()
if(NOT DEFINED WORK_DIR OR WORK_DIR STREQUAL "")
    message(FATAL_ERROR "WORK_DIR is required")
endif()

file(REMOVE_RECURSE "${WORK_DIR}")
file(MAKE_DIRECTORY "${WORK_DIR}/cpp" "${WORK_DIR}/swift")

execute_process(
    COMMAND "${TEST_EXE}" --write-paper-fixture "${WORK_DIR}/cpp"
    RESULT_VARIABLE write_result
    OUTPUT_VARIABLE write_output
    ERROR_VARIABLE write_error
)
if(NOT write_result EQUAL 0)
    message(FATAL_ERROR "C++ paper fixture write failed: ${write_output}${write_error}")
endif()

file(WRITE "${WORK_DIR}/stub.swift" [=[
import Foundation

enum PaperSource: String, Codable {
    case builtin
    case system
    case custom
}

struct PaperSpec: Codable, Hashable, Identifiable {
    var id: String
    var name: String
    var widthInches: Double
    var heightInches: Double
    var source: PaperSource

    var validationMessage: String? {
        guard widthInches.isFinite, heightInches.isFinite,
              widthInches >= 0.25, heightInches >= 0.25,
              widthInches <= 8.5, heightInches <= 11.7 else {
            return "invalid"
        }
        return nil
    }
}

struct PersistedSettings: Codable {}
struct UserPreset: Codable {}
]=])

file(WRITE "${WORK_DIR}/main.swift" [=[
import Foundation

let arguments = CommandLine.arguments
guard arguments.count == 3 else {
    FileHandle.standardError.write(Data("usage: paper_probe CPP_FILE SWIFT_DIR\n".utf8))
    exit(2)
}

do {
    let cppText = try String(contentsOfFile: arguments[1], encoding: .utf8)
    let loaded = PaperStore.parseCustomPapers(cppText)
    guard loaded.count == 1,
          loaded[0].id == "custom.cpp",
          loaded[0].name == "C++ Paper",
          loaded[0].widthInches == 100.0 / 25.4,
          loaded[0].heightInches == 200.0 / 25.4 else {
        FileHandle.standardError.write(Data("Swift could not read C++ paper fixture\n".utf8))
        exit(1)
    }

    let swiftPaper = PaperSpec(
        id: "custom.swift",
        name: "Swift Paper",
        widthInches: 100.0 / 25.4,
        heightInches: 200.0 / 25.4,
        source: .custom
    )
    let outputPath = arguments[2] + "/custom-papers.v30"
    let serialized = PaperStore.serializeCustomPapers([swiftPaper])
    try serialized.write(toFile: outputPath, atomically: true, encoding: .utf8)
} catch {
    FileHandle.standardError.write(Data("Swift paper interop failed: \(error)\n".utf8))
    exit(1)
}
]=])

execute_process(
    COMMAND "${XCRUN}" swiftc
            -swift-version 6
            -framework ApplicationServices
            -o "${WORK_DIR}/paper_probe"
            "${WORK_DIR}/stub.swift"
            "${PROJECT_ROOT}/platform/macos/V30Scan/PaperSupport.swift"
            "${WORK_DIR}/main.swift"
    RESULT_VARIABLE compile_result
    OUTPUT_VARIABLE compile_output
    ERROR_VARIABLE compile_error
)
if(NOT compile_result EQUAL 0)
    message(FATAL_ERROR "Swift paper probe failed to compile: ${compile_output}${compile_error}")
endif()

execute_process(
    COMMAND "${WORK_DIR}/paper_probe" "${WORK_DIR}/cpp/custom-papers.v30" "${WORK_DIR}/swift"
    RESULT_VARIABLE swift_result
    OUTPUT_VARIABLE swift_output
    ERROR_VARIABLE swift_error
)
if(NOT swift_result EQUAL 0)
    message(FATAL_ERROR "Swift paper interop failed: ${swift_output}${swift_error}")
endif()

execute_process(
    COMMAND "${TEST_EXE}" --verify-paper-fixture "${WORK_DIR}/swift"
    RESULT_VARIABLE verify_result
    OUTPUT_VARIABLE verify_output
    ERROR_VARIABLE verify_error
)
if(NOT verify_result EQUAL 0)
    message(FATAL_ERROR "C++ could not read Swift paper fixture: ${verify_output}${verify_error}")
endif()

file(REMOVE_RECURSE "${WORK_DIR}")
