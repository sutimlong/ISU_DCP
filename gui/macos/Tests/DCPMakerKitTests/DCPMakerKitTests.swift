import Foundation
import XCTest

@testable import DCPMakerKit

/// Written by `dcpmaker new p.json --title Test --sound-language zh --studio ISU`
/// then `dcpmaker add p.json marker FFEC 100` (kept verbatim).
let cliProject = """
  {
    "format": "dcpmaker-project",
    "version": 1,
    "title": "Test",
    "kind": "feature",
    "container": "2k-flat",
    "fit": "fit",
    "frame_rate": null,
    "color": "rec709",
    "target_mbps": 150,
    "issuer": "dcpmaker",
    "sound_language": "zh",
    "release_territory": null,
    "isdcf": {
      "title": "", "content_type": "", "version": 1, "audio_language": "", "subtitle_language": "",
      "territory": "INT", "rating": "", "studio": "ISU", "facility": ""
    },
    "video": null,
    "audio": [],
    "subtitles": [],
    "reel_seconds": 0.0,
    "markers": { "FFEC": 100 },
    "output": ""
  }
  """

/// Shape of `dcpmaker verify --json` (findings shortened).
let cliReport = """
  {
   "dcp": "/tmp/dcp", "tool": "dcpmaker 0.1.0", "checked_at": "2026-12-03T10:59:30+00:00",
   "summary": { "errors": 1, "warnings": 1, "infos": 1, "ok": false },
   "cpls": [ { "file": "CPL_c436fe87.xml", "id": "urn:uuid:c436fe87-765b-4791-be13-cfd058c9b52c",
     "content_title": "CLITEST_FTR-1_F_EN-ZH_TW_51_2K_ISU_20261203_ISU_SMPTE_OV", "kind": "feature",
     "reels": 2, "duration": 240, "edit_rate": "24", "width": 1998, "height": 1080, "signed": true, "encrypted": false } ],
   "findings": [
    { "rule": "PKL-HASH", "level": "error", "message": "hash differs", "location": "j2c_1.mxf" },
    { "rule": "SIG-MISSING", "level": "warning", "message": "unsigned", "location": "" },
    { "rule": "J2K-INFO", "level": "info", "message": "transform 9/7", "location": "j2c_1.mxf" }
   ]
  }
  """

final class ProjectTests: XCTestCase {
  func testReadsWhatTheCLIWrites() throws {
    let p = try JSONDecoder().decode(Project.self, from: Data(cliProject.utf8))
    XCTAssertEqual(p.title, "Test")
    XCTAssertEqual(p.kind, "feature")
    XCTAssertNil(p.frameRate)
    XCTAssertNil(p.video)
    XCTAssertEqual(p.isdcf.studio, "ISU")
    XCTAssertEqual(p.isdcf.territory, "INT")
    XCTAssertEqual(p.markers, ["FFEC": 100])
  }

  func testRoundTripAndSchemaKeys() throws {
    var p = Project(title: "片名 Ω")
    p.video = .init(path: "media/film.mov")
    var a = Project.Audio(path: "/abs/sound.wav")
    a.map = ["L", "R", "C", "LFE", "Ls", "Rs"]
    p.audio = [a]
    p.subtitles = [.init(path: "zh.srt", language: "zh", font: "font.ttf")]
    p.frameRate = 24
    p.releaseTerritory = "TW"
    p.markers = ["FFEC": 10, "FFMC": 20]
    let data = try p.jsonData()
    XCTAssertEqual(try JSONDecoder().decode(Project.self, from: data), p)

    // Every key the app writes is one the schema (and so the CLI) accepts.
    let schemaURL = URL(fileURLWithPath: #filePath)
      .deletingLastPathComponent().appendingPathComponent("../../../../docs/project.schema.json").standardizedFileURL
    let schema = try JSONSerialization.jsonObject(with: Data(contentsOf: schemaURL)) as! [String: Any]
    let props = schema["properties"] as! [String: Any]
    let written = try JSONSerialization.jsonObject(with: data) as! [String: Any]
    XCTAssertEqual(Set(written.keys).subtracting(props.keys), [])
    for key in schema["required"] as! [String] { XCTAssertNotNil(written[key], key) }
    let isdcfProps = ((props["isdcf"] as! [String: Any])["properties"] as! [String: Any]).keys
    XCTAssertEqual(Set((written["isdcf"] as! [String: Any]).keys).subtracting(isdcfProps), [])
    let subtitleProps = (((props["subtitles"] as! [String: Any])["items"] as! [String: Any])["properties"] as! [String: Any]).keys
    XCTAssertEqual(Set(((written["subtitles"] as! [[String: Any]])[0]).keys).subtracting(subtitleProps), [])
    // Enumerations the app offers are the schema's.
    let labels = ((props["markers"] as! [String: Any])["propertyNames"] as! [String: Any])["enum"] as! [String]
    XCTAssertEqual(Set(Vocabulary.markerLabels.map(\.id)), Set(labels))
    let kinds = (props["kind"] as! [String: Any])["enum"] as! [String]
    XCTAssertEqual(Set(Vocabulary.kinds.map(\.id)), Set(kinds))
    let containers = (props["container"] as! [String: Any])["enum"] as! [String]
    XCTAssertEqual(Set(Vocabulary.containers.map(\.id)), Set(containers))
    let targets = ((((props["audio"] as! [String: Any])["items"] as! [String: Any])["properties"] as! [String: Any])["map"]
      as! [String: Any])["items"] as! [String: Any]
    XCTAssertEqual(Set(Vocabulary.channelTargets.map(\.id)), Set(targets["enum"] as! [String]))
  }

  func testRejectsOtherJSON() {
    XCTAssertThrowsError(try JSONDecoder().decode(Project.self, from: Data(#"{"title":"x"}"#.utf8))) { e in
      XCTAssertEqual(e as? ProjectError, .notAProject)
    }
    XCTAssertThrowsError(
      try JSONDecoder().decode(Project.self, from: Data(#"{"format":"dcpmaker-project","version":2}"#.utf8)))
  }

  func testSaveIsAtomicAndTracksFileName() throws {
    let dir = FileManager.default.temporaryDirectory.appendingPathComponent(UUID().uuidString)
    try FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)
    defer { try? FileManager.default.removeItem(at: dir) }
    let url = dir.appendingPathComponent("My Film.dcpmaker")
    try Project(title: "A").save(to: url)
    XCTAssertEqual(try Project.load(from: url).title, "A")
    XCTAssertEqual(Project.tracksURL(for: url).lastPathComponent, "My Film.tracks.json")
  }

  func testStoredPaths() {
    let folder = URL(fileURLWithPath: "/Users/a/Film")
    XCTAssertEqual(ProjectPath.stored(URL(fileURLWithPath: "/Users/a/Film/media/x.mov"), projectFolder: folder), "media/x.mov")
    XCTAssertEqual(ProjectPath.stored(URL(fileURLWithPath: "/Users/a/Filmography/x.mov"), projectFolder: folder),
                   "/Users/a/Filmography/x.mov")
    XCTAssertEqual(ProjectPath.stored(URL(fileURLWithPath: "/tmp/x.mov"), projectFolder: nil), "/tmp/x.mov")
    XCTAssertEqual(ProjectPath.resolve("media/x.mov", projectFolder: folder).path, "/Users/a/Film/media/x.mov")
    XCTAssertEqual(ProjectPath.resolve("/tmp/x.mov", projectFolder: folder).path, "/tmp/x.mov")
  }
}

final class LogicTests: XCTestCase {
  func testFramingMatchesThePlacementRule() {
    // Same aspect: identity.
    XCTAssertEqual(Framing.place(sourceWidth: 1998, sourceHeight: 1080, container: "2k-flat", fit: "fit"),
                   .init(width: 1998, height: 1080, cropped: false))
    XCTAssertEqual(Framing.place(sourceWidth: 2048, sourceHeight: 858, container: "2k-scope", fit: "fit"),
                   .init(width: 2048, height: 858, cropped: false))
    // 16:9 in Flat: pillarbox to 1920 (even, like 1998).
    XCTAssertEqual(Framing.place(sourceWidth: 1920, sourceHeight: 1080, container: "2k-flat", fit: "fit"),
                   .init(width: 1920, height: 1080, cropped: false))
    // 16:9 in Scope: 858 * 16/9 = 1525.3 -> nearest even 1526.
    XCTAssertEqual(Framing.place(sourceWidth: 1920, sourceHeight: 1080, container: "2k-scope", fit: "fit").width, 1526)
    // Scope picture in Flat: letterbox 1998 / 2.387 = 837.1 -> 838.
    XCTAssertEqual(Framing.place(sourceWidth: 2048, sourceHeight: 858, container: "2k-flat", fit: "fit").height, 838)
    XCTAssertTrue(Framing.place(sourceWidth: 1920, sourceHeight: 1080, container: "2k-scope", fit: "fill").cropped)
    XCTAssertEqual(Framing.nearestWithEvenRemainder(1999, 1998), 1998)
    XCTAssertEqual(Framing.nearestWithEvenRemainder(0.2, 858), 2)
  }

  func testTimecode() {
    XCTAssertEqual(Timecode.string(frames: 0, fps: 24), "00:00:00:00")
    XCTAssertEqual(Timecode.string(frames: 24 * 3661 + 5, fps: 24), "01:01:01:05")
    XCTAssertEqual(Timecode.frames("01:01:01:05", fps: 24), 24 * 3661 + 5)
    XCTAssertEqual(Timecode.frames("00:10:00", fps: 24), 240)
    XCTAssertEqual(Timecode.frames("2640", fps: 24), 2640)
    XCTAssertNil(Timecode.frames("00:00:00:24", fps: 24))
    XCTAssertNil(Timecode.frames("ab", fps: 24))
    XCTAssertEqual(Timecode.duration(seconds: 125), "2:05")
    XCTAssertEqual(Timecode.duration(seconds: 3725), "1:02:05")
  }

  func testProgressLines() {
    XCTAssertEqual(ProgressLine.parse("progress picture 120 2880"), .init(phase: "picture", done: 120, total: 2880))
    XCTAssertEqual(ProgressLine.parse("progress picture 5 -1")?.total, nil)
    XCTAssertEqual(ProgressLine.parse("progress sound 1 1")?.fraction, 1)
    XCTAssertNil(ProgressLine.parse("picture: 120 frames (55.0 fps)"))
  }

  func testVerifyReport() throws {
    let r = try JSONDecoder().decode(VerifyReport.self, from: Data(cliReport.utf8))
    XCTAssertFalse(r.summary.ok)
    XCTAssertEqual(r.cpls.first?.width, 1998)
    XCTAssertEqual(r.findings.map(\.level), [.error, .warning, .info])
    XCTAssertTrue(VerifyReport.Level.error < .warning)
    XCTAssertEqual(Set(r.findings.map(\.id)).count, 3)
  }

  func testProbeDecoding() throws {
    let media = """
      {"file":"m.mkv","kind":"media","video":{"width":1920,"height":1080,"frame_rate":[24000,1001],
       "sample_aspect_ratio":[1,1],"frame_count":240,"duration_seconds":10.0,"codec":"ffv1","pixel_format":"yuv422p10le",
       "bits":10,"color":{"primaries":"unknown","transfer":"unknown","matrix":"unknown","range":"tv"}},
       "audio":{"sample_rate":48000,"channels":6,"layout":"5.1","channel_names":["FL","FR","FC","LFE","SL","SR"],
       "codec":"pcm_s24le","bits":24,"duration_seconds":null}}
      """
    let m = try JSONDecoder().decode(ProbeResult.self, from: Data(media.utf8))
    XCTAssertEqual(m.video?.fpsText, "23.976")
    XCTAssertEqual(m.audio?.channels, 6)
    let srt = """
      {"file":"zh.srt","kind":"subtitle","subtitle":{"cues":2,"first_ms":6000,"last_ms":9500,"characters":12,
       "findings":[],"font":{"file":"f.ttf","family":"Arial","missing":"你好","missing_count":2}}}
      """
    let s = try JSONDecoder().decode(ProbeResult.self, from: Data(srt.utf8))
    XCTAssertEqual(s.subtitle?.font?.missingCount, 2)
  }

  func testReadiness() throws {
    var p = Project(title: "")
    XCTAssertFalse(Readiness.check(p).canBuild)
    p.title = "Film"
    p.video = .init(path: "a.mov")
    p.audio = [.init(path: "a.mov")]
    p.soundLanguage = "zh"
    XCTAssertFalse(Readiness.check(p).canBuild)  // a feature without FFEC/FFMC
    p.markers = ["FFEC": 1, "FFMC": 2]
    XCTAssertTrue(Readiness.check(p).canBuild)
    p.subtitles = [.init(path: "zh.srt", language: "zh-Hant", font: "f.ttf")]
    let r = Readiness.check(p, subtitleFontMissing: 0)
    XCTAssertTrue(r.canBuild)
    XCTAssertEqual(r.problems.map(\.id), ["clairmeta_language"])  // advice only
    XCTAssertFalse(Readiness.check(p, subtitleFontMissing: 3).canBuild)
    XCTAssertTrue(Readiness.looksLikeLanguageTag("zh-Hant"))
    XCTAssertFalse(Readiness.looksLikeLanguageTag("中文"))
  }

  /// The app is called ISU DCP: in its windows (AppInfo.name) and as a bundle
  /// (NAME in build_app.sh: file name, CFBundleName, executable). The command
  /// line tool keeps its own name, dcpmaker.
  func testAppNameIsTheSameInTheAppAndTheBundle() throws {
    XCTAssertEqual(AppInfo.name, "ISU DCP")
    let script = URL(fileURLWithPath: #filePath)
      .deletingLastPathComponent().appendingPathComponent("../../build_app.sh").standardizedFileURL
    let text = try String(contentsOf: script, encoding: .utf8)
    XCTAssertTrue(text.contains("NAME=\"\(AppInfo.name)\"\n"), "build_app.sh names the bundle differently")
    // Nothing in the bundle is still called by the old name.
    XCTAssertFalse(text.contains("<string>DCPMaker"), "old name left in Info.plist")
  }

  /// APFS is case-insensitive: a Contents/MacOS/dcpmaker would *be* an app
  /// executable called DCPMaker (the name of the Swift product), so the CLI
  /// lives in Contents/Helpers and the app must never pick itself as the CLI.
  func testLocateUsesHelpersAndNeverTheAppItself() throws {
    let fm = FileManager.default
    let app = fm.temporaryDirectory.appendingPathComponent("Fake-\(UUID().uuidString).app")
    defer { try? fm.removeItem(at: app) }
    let macos = app.appendingPathComponent("Contents/MacOS")
    let helpers = app.appendingPathComponent("Contents/Helpers")
    try fm.createDirectory(at: macos, withIntermediateDirectories: true)
    try fm.createDirectory(at: helpers, withIntermediateDirectories: true)
    let own = macos.appendingPathComponent("DCPMaker")
    let cli = helpers.appendingPathComponent("dcpmaker")
    for f in [own, cli] {
      try Data("#!/bin/sh\n".utf8).write(to: f)
      try fm.setAttributes([.posixPermissions: 0o755], ofItemAtPath: f.path)
    }
    let env = ["PATH": macos.path]
    XCTAssertEqual(CLI.locate(bundleURL: app, ownExecutable: own, environment: env)?.standardizedFileURL,
                   cli.standardizedFileURL)
    try fm.removeItem(at: cli)
    XCTAssertNil(CLI.locate(bundleURL: app, ownExecutable: own, environment: env))
    XCTAssertNil(CLI.locate(override: own.path.lowercased(), bundleURL: app, ownExecutable: own, environment: env))
  }

  func testCLIMessagesAndLines() {
    XCTAssertEqual(CLI.message(from: "warning: x\ndcpmaker probe: no such file: /a\n"), "no such file: /a")
    var lines: [String] = []
    let r = LineReader { lines.append($0) }
    r.feed(Data("progress pic".utf8))
    r.feed(Data("ture 1 2\nnext\r\nlast".utf8))
    r.finish()
    XCTAssertEqual(lines, ["progress picture 1 2", "next", "last"])
  }
}

/// Runs the real CLI when DCPMAKER_PATH points at it (ctest sets it).
final class CLIIntegrationTests: XCTestCase {
  func testVersionAndProbeError() async throws {
    guard let exe = ProcessInfo.processInfo.environment["DCPMAKER_PATH"],
          FileManager.default.isExecutableFile(atPath: exe) else { throw XCTSkip("DCPMAKER_PATH not set") }
    let cli = CLI(executable: URL(fileURLWithPath: exe))
    let v = try await cli.run(["version"])
    XCTAssertTrue(v.succeeded)
    XCTAssertTrue(v.stdout.hasPrefix("dcpmaker "))
    do {
      _ = try await cli.json(ProbeResult.self, ["probe", "/nonexistent.mov"])
      XCTFail("probe of a missing file succeeded")
    } catch let f as CLI.Failure {
      XCTAssertEqual(f.status, 1)
      XCTAssertTrue(f.message.contains("no such file"), f.message)
    }
    let p = try await cli.run(["encode"])
    XCTAssertEqual(p.status, 2)  // usage error
  }
}
