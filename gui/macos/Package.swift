// swift-tools-version: 6.0
// ISU DCP for macOS (Swift product "DCPMaker"): a SwiftUI front end that drives the dcpmaker command
// line tool. Build the .app with gui/macos/build_app.sh.
import PackageDescription

let package = Package(
  name: "DCPMaker",
  defaultLocalization: "zh-Hant",
  platforms: [.macOS(.v14)],
  products: [
    .executable(name: "DCPMaker", targets: ["DCPMaker"]),
  ],
  targets: [
    // Everything that is not a view: project file, CLI runner, reports.
    .target(name: "DCPMakerKit"),
    .executableTarget(name: "DCPMaker", dependencies: ["DCPMakerKit"]),
    .testTarget(name: "DCPMakerKitTests", dependencies: ["DCPMakerKit"]),
  ]
)
