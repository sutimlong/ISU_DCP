import Foundation
import XCTest

@testable import DCPMakerKit

/// The step-by-step flow of the app and the frame arithmetic of the preview.
final class FlowTests: XCTestCase {
  private func project(_ edit: (inout Project) -> Void = { _ in }) -> Project {
    var p = Project(title: "海港")
    p.kind = "short"
    p.soundLanguage = "zh"
    edit(&p)
    return p
  }

  private func progress(_ step: FlowStep, _ p: Project, fontMissing: Int? = nil) -> Flow.Progress {
    Flow.progress(of: step, project: p, readiness: Readiness.check(p, subtitleFontMissing: fontMissing))
  }

  func testStepsRunInOrder() {
    XCTAssertEqual(FlowStep.allCases, [.picture, .sound, .subtitles, .details, .markers, .build, .verify])
    XCTAssertEqual(FlowStep.picture.number, 1)
    XCTAssertEqual(FlowStep.verify.number, 7)
    XCTAssertNil(FlowStep.picture.previous)
    XCTAssertEqual(FlowStep.picture.next, .sound)
    XCTAssertEqual(FlowStep.build.previous, .markers)
    XCTAssertEqual(FlowStep.build.next, .verify)
    XCTAssertNil(FlowStep.verify.next)
    XCTAssertEqual(FlowStep.inputs, [.picture, .sound, .subtitles, .details, .markers])
  }

  func testEveryReadinessSectionBelongsToOneStep() {
    XCTAssertEqual(Flow.step(for: .video), .picture)
    XCTAssertEqual(Flow.step(for: .audio), .sound)
    XCTAssertEqual(Flow.step(for: .subtitles), .subtitles)
    XCTAssertEqual(Flow.step(for: .general), .details)
    XCTAssertEqual(Flow.step(for: .markers), .markers)
  }

  func testProgressOfANewProject() {
    let p = project()
    XCTAssertEqual(progress(.picture, p), .missing(["影像"]))
    XCTAssertEqual(progress(.sound, p), .missing(["聲音"]))
    XCTAssertEqual(progress(.subtitles, p), .optional)   // nothing added, nothing needed
    XCTAssertEqual(progress(.details, p), .complete)     // the title comes from the file name
    XCTAssertEqual(progress(.markers, p), .optional)     // a short film needs none
    XCTAssertFalse(Flow.canContinue(progress(.picture, p)))
    XCTAssertTrue(Flow.canContinue(progress(.subtitles, p)))
    XCTAssertTrue(Flow.canContinue(progress(.details, p)))
  }

  func testProgressFollowsTheProject() {
    var p = project {
      $0.video = .init(path: "a.mov")
      $0.audio = [.init(path: "a.wav")]
    }
    XCTAssertEqual(progress(.picture, p), .complete)
    XCTAssertEqual(progress(.sound, p), .complete)

    p.soundLanguage = ""
    XCTAssertEqual(progress(.sound, p), .missing(["對白語言"]))
    p.soundLanguage = "zh"

    p.title = "  "
    XCTAssertEqual(progress(.details, p), .missing(["片名"]))
    p.title = "海港"

    // A subtitle needs a language and a font that has every character.
    p.subtitles = [.init(path: "a.srt", language: "zh", font: "")]
    XCTAssertEqual(progress(.subtitles, p), .missing(["字幕字型"]))
    p.subtitles[0].font = "a.ttf"
    XCTAssertEqual(progress(.subtitles, p, fontMissing: 3), .missing(["字幕字型"]))
    XCTAssertEqual(progress(.subtitles, p, fontMissing: 0), .complete)
    // Advice (ClairMeta cannot read zh-Hant) does not hold the step back.
    p.subtitles[0].language = "zh-Hant"
    XCTAssertEqual(progress(.subtitles, p, fontMissing: 0), .complete)

    // A feature needs FFEC and FFMC; any other kind may leave markers out.
    p.kind = "feature"
    XCTAssertEqual(progress(.markers, p), .missing(["片尾標記"]))
    p.markers = ["FFEC": 100, "FFMC": 100]
    XCTAssertEqual(progress(.markers, p), .complete)
    p.kind = "short"
    p.markers = ["FFTC": 10]
    XCTAssertEqual(progress(.markers, p), .complete)
  }

  func testLandingStep() {
    var p = project()
    func landing(hasOutput: Bool = false) -> FlowStep {
      Flow.landing(project: p, readiness: Readiness.check(p), hasOutput: hasOutput)
    }
    XCTAssertEqual(landing(), .picture)                  // a new project starts at step 1
    p.video = .init(path: "a.mov")
    XCTAssertEqual(landing(), .sound)                    // the first step still missing something
    p.audio = [.init(path: "a.wav")]
    XCTAssertEqual(landing(), .build)                    // everything is in: ready to build
    XCTAssertEqual(landing(hasOutput: true), .verify)    // built before: show the result
    p.title = ""
    XCTAssertEqual(landing(hasOutput: true), .details)   // something broke since
  }

  func testSidebarMarks() {
    XCTAssertEqual(Flow.mark(step: .sound, current: .sound, progress: .missing(["聲音"])), .current)
    XCTAssertEqual(Flow.mark(step: .picture, current: .sound, progress: .complete), .done)
    XCTAssertEqual(Flow.mark(step: .subtitles, current: .sound, progress: .optional), .optional)
    // Missing items ahead are simply not done yet; behind the current step they need attention.
    XCTAssertEqual(Flow.mark(step: .details, current: .sound, progress: .missing(["片名"])), .upcoming)
    XCTAssertEqual(Flow.mark(step: .picture, current: .details, progress: .missing(["影像"])), .attention)
  }

  func testPreviewFrameArithmetic() {
    let ntsc = PreviewClock(rate: [24000, 1001], frameCount: 2880)
    XCTAssertEqual(ntsc.fps, 23.976, accuracy: 0.001)
    // Frame N starts at N * 1001 / 24000 s, exactly, in the time scale of the rate.
    XCTAssertEqual(ntsc.time(ofFrame: 0).value, 0)
    XCTAssertEqual(ntsc.time(ofFrame: 24).value, 24 * 1001)
    XCTAssertEqual(ntsc.time(ofFrame: 24).timescale, 24000)
    for n in [0, 1, 23, 24, 1000, 2879] {
      XCTAssertEqual(ntsc.frame(atSeconds: ntsc.seconds(ofFrame: n)), n, "frame \(n)")
      // Anywhere inside the frame is still that frame.
      XCTAssertEqual(ntsc.frame(atSeconds: ntsc.seconds(ofFrame: n) + 0.02), n, "inside frame \(n)")
    }
    XCTAssertEqual(ntsc.frame(atSeconds: -1), 0)
    XCTAssertEqual(ntsc.frame(atSeconds: 9999), 2879)     // never past the last frame
    XCTAssertEqual(ntsc.clamp(-5), 0)
    XCTAssertEqual(ntsc.clamp(5000), 2879)
    XCTAssertEqual(ntsc.lastFrame, 2879)

    let film = PreviewClock(rate: [24, 1], frameCount: nil)
    XCTAssertEqual(film.frame(atSeconds: 2.5), 60)
    XCTAssertEqual(film.clamp(1_000_000), 1_000_000)      // length unknown: no upper limit
    XCTAssertNil(film.lastFrame)

    // A rate that cannot be right falls back to 24 fps rather than dividing by zero.
    let broken = PreviewClock(rate: [0, 0], frameCount: 10)
    XCTAssertEqual(broken.fps, 24)
    XCTAssertEqual(broken.frame(atSeconds: 0.5), 9)
  }

  func testSequenceFiles() throws {
    XCTAssertEqual(SequenceFiles.path("frames/f_%06d.tif", 12), "frames/f_000012.tif")
    XCTAssertEqual(SequenceFiles.path("shot.%d.dpx", 7), "shot.7.dpx")
    XCTAssertEqual(SequenceFiles.path("100%%/f_%03d.png", 1), "100%/f_001.png")
    XCTAssertNil(SequenceFiles.path("no_number.tif", 1))

    let dir = FileManager.default.temporaryDirectory.appendingPathComponent("seq-\(UUID().uuidString)")
    try FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)
    defer { try? FileManager.default.removeItem(at: dir) }
    let pattern = dir.appendingPathComponent("f_%04d.png").path
    for n in 1000..<1037 {
      FileManager.default.createFile(atPath: SequenceFiles.path(pattern, n)!, contents: Data())
    }
    FileManager.default.createFile(atPath: SequenceFiles.path(pattern, 1040)!, contents: Data())  // after a gap: not counted
    XCTAssertEqual(SequenceFiles.count(pattern: pattern, start: 1000), 37)
    XCTAssertEqual(SequenceFiles.count(pattern: pattern, start: 1036), 1)
    XCTAssertEqual(SequenceFiles.count(pattern: pattern, start: 0), 0)
    XCTAssertEqual(SequenceFiles.count(pattern: "no_number.tif", start: 0), 0)
  }

  func testFrameShotDecoding() throws {
    let json = #"{ "file": "/a/b.mkv", "index": 100, "width": 320, "height": 180, "out": "/tmp/f.png" }"#
    let shot = try JSONDecoder().decode(FrameShot.self, from: Data(json.utf8))
    XCTAssertEqual(shot, FrameShot(file: "/a/b.mkv", index: 100, width: 320, height: 180, out: "/tmp/f.png"))
  }

  func testFramingDescription() {
    // 1920x1080 in 2K Flat: 1920 wide, bars of 39 pixels left and right.
    XCTAssertEqual(Framing.describe(sourceWidth: 1920, sourceHeight: 1080, container: "2k-flat", fit: "fit"),
                   "畫面 1920 × 1080，左右各留 39 像素黑邊")
    XCTAssertEqual(Framing.describe(sourceWidth: 1920, sourceHeight: 1080, container: "2k-scope", fit: "fit"),
                   "畫面 1526 × 858，左右各留 261 像素黑邊")
    XCTAssertEqual(Framing.describe(sourceWidth: 1920, sourceHeight: 1080, container: "2k-flat", fit: "fill"),
                   "來源 1920 × 1080 會裁切以填滿 1998 × 1080")
    XCTAssertEqual(Framing.describe(sourceWidth: 1998, sourceHeight: 1080, container: "2k-flat", fit: "fit"),
                   "來源 1998 × 1080 完整填滿 1998 × 1080")
    XCTAssertEqual(Framing.describe(sourceWidth: 2048, sourceHeight: 858, container: "2k-flat", fit: "fit"),
                   "畫面 1998 × 838，上下各留 121 像素黑邊")
  }
}
