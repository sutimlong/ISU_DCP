import Foundation

/// Finds and runs the dcpmaker command line tool.
public struct CLI: Sendable {
  public let executable: URL
  public var environment: [String: String]

  public init(executable: URL, environment: [String: String] = [:]) {
    self.executable = executable
    self.environment = environment
  }

  /// Where to look, in order: an explicit path (Settings), the copy inside
  /// the app bundle (Contents/Helpers/dcpmaker), DCPMAKER_PATH, then PATH and
  /// the usual Homebrew folders.
  ///
  /// The CLI is not in Contents/MacOS: on a case-insensitive volume
  /// "dcpmaker" there would name an app executable called "DCPMaker" (the
  /// Swift product, and the bundle's executable before it was renamed). For
  /// the same reason a candidate that is the app itself is skipped.
  public static func locate(override: String? = nil, bundleURL: URL? = Bundle.main.bundleURL,
                            ownExecutable: URL? = Bundle.main.executableURL,
                            environment: [String: String] = ProcessInfo.processInfo.environment) -> URL? {
    let fm = FileManager.default
    var candidates: [URL] = []
    if let o = override, !o.isEmpty { candidates.append(URL(fileURLWithPath: (o as NSString).expandingTildeInPath)) }
    if let b = bundleURL { candidates.append(b.appendingPathComponent("Contents/Helpers/dcpmaker")) }
    if let e = environment["DCPMAKER_PATH"], !e.isEmpty { candidates.append(URL(fileURLWithPath: e)) }
    let path = (environment["PATH"] ?? "").split(separator: ":").map(String.init) + ["/opt/homebrew/bin", "/usr/local/bin"]
    candidates += path.map { URL(fileURLWithPath: $0).appendingPathComponent("dcpmaker") }
    return candidates.first { fm.isExecutableFile(atPath: $0.path) && !isSameFile($0, ownExecutable) }
  }

  /// Same file on disk (inode), whatever the case or symlinks of the path.
  static func isSameFile(_ a: URL, _ b: URL?) -> Bool {
    guard let b,
          let x = try? FileManager.default.attributesOfItem(atPath: a.resolvingSymlinksInPath().path),
          let y = try? FileManager.default.attributesOfItem(atPath: b.resolvingSymlinksInPath().path)
    else { return false }
    return (x[.systemFileNumber] as? Int) == (y[.systemFileNumber] as? Int)
      && (x[.systemNumber] as? Int) == (y[.systemNumber] as? Int)
  }

  /// Default keystore folder, same rule as the CLI (keystore_dir in main.cpp).
  public static func defaultKeystore(environment: [String: String] = ProcessInfo.processInfo.environment) -> URL {
    if let e = environment["DCPMAKER_KEYSTORE"], !e.isEmpty { return URL(fileURLWithPath: e) }
    if let x = environment["XDG_CONFIG_HOME"], !x.isEmpty {
      return URL(fileURLWithPath: x).appendingPathComponent("dcpmaker/keystore")
    }
    return FileManager.default.homeDirectoryForCurrentUser.appendingPathComponent(".config/dcpmaker/keystore")
  }

  public enum Stream: Sendable { case stdout, stderr }

  public struct Result: Sendable {
    public var status: Int32
    public var stdout: String
    public var stderr: String
    public var succeeded: Bool { status == 0 }
  }

  public struct Failure: LocalizedError, Sendable {
    public var status: Int32
    public var message: String
    public var errorDescription: String? { message }
  }

  /// Runs to the end, collecting both streams.
  public func run(_ arguments: [String], in directory: URL? = nil) async throws -> Result {
    let job = Job(cli: self, arguments: arguments, directory: directory)
    var out = "", err = ""
    for try await event in job.events() {
      switch event {
      case .line(.stdout, let l): out += l + "\n"
      case .line(.stderr, let l): err += l + "\n"
      case .exit(let status): return Result(status: status, stdout: out, stderr: err)
      }
    }
    return Result(status: -1, stdout: out, stderr: err)
  }

  /// Runs and decodes stdout as JSON; a failure carries the CLI's message.
  public func json<T: Decodable>(_ type: T.Type, _ arguments: [String]) async throws -> T {
    let r = try await run(arguments)
    guard r.succeeded else { throw Failure(status: r.status, message: CLI.message(from: r.stderr)) }
    return try JSONDecoder().decode(T.self, from: Data(r.stdout.utf8))
  }

  /// The useful part of a CLI error: "dcpmaker probe: no such file: x" -> "no such file: x".
  public static func message(from stderr: String) -> String {
    let lines = stderr.split(separator: "\n").map(String.init).filter { !$0.isEmpty }
    guard let last = lines.last else { return "dcpmaker 沒有說明原因就結束了。" }
    if last.hasPrefix("dcpmaker "), let colon = last.firstIndex(of: ":") {
      return String(last[last.index(after: colon)...]).trimmingCharacters(in: .whitespaces)
    }
    return last
  }

  /// One running dcpmaker process whose output arrives line by line.
  public final class Job: @unchecked Sendable {
    public enum Event: Sendable {
      case line(Stream, String)
      case exit(Int32)
    }

    private let process = Process()
    private let lock = NSLock()
    private var cancelled = false

    public init(cli: CLI, arguments: [String], directory: URL? = nil) {
      process.executableURL = cli.executable
      process.arguments = arguments
      if let d = directory { process.currentDirectoryURL = d }
      var env = ProcessInfo.processInfo.environment
      for (k, v) in cli.environment { env[k] = v }
      process.environment = env
    }

    public var wasCancelled: Bool {
      lock.lock()
      defer { lock.unlock() }
      return cancelled
    }

    /// Starts the process. Lines from both streams, then the exit status.
    public func events() -> AsyncThrowingStream<Event, Error> {
      AsyncThrowingStream { continuation in
        let out = Pipe(), err = Pipe()
        process.standardOutput = out
        process.standardError = err
        process.standardInput = FileHandle.nullDevice
        let group = DispatchGroup()
        for (pipe, stream) in [(out, Stream.stdout), (err, Stream.stderr)] {
          group.enter()
          let reader = LineReader { continuation.yield(.line(stream, $0)) }
          pipe.fileHandleForReading.readabilityHandler = { h in
            let data = h.availableData
            if data.isEmpty {
              h.readabilityHandler = nil
              reader.finish()
              group.leave()
            } else {
              reader.feed(data)
            }
          }
        }
        process.terminationHandler = { p in
          // Both pipes drain before the exit event, so no line is lost.
          group.notify(queue: .global()) {
            continuation.yield(.exit(p.terminationStatus))
            continuation.finish()
          }
        }
        continuation.onTermination = { [weak self] reason in
          if case .cancelled = reason { self?.cancel() }
        }
        do {
          try process.run()
        } catch {
          continuation.finish(throwing: error)
        }
      }
    }

    /// SIGTERM; dcpmaker leaves tmp_* files that the next `encode --force` removes.
    public func cancel() {
      lock.lock()
      cancelled = true
      lock.unlock()
      if process.isRunning { process.terminate() }
    }
  }
}

/// Splits a byte stream into UTF-8 lines (CR or LF), tolerating partial reads.
final class LineReader: @unchecked Sendable {
  private var buffer = Data()
  private let emit: (String) -> Void
  private let lock = NSLock()

  init(emit: @escaping (String) -> Void) { self.emit = emit }

  func feed(_ data: Data) {
    lock.lock()
    defer { lock.unlock() }
    buffer.append(data)
    while let i = buffer.firstIndex(where: { $0 == 0x0A || $0 == 0x0D }) {
      let line = buffer[buffer.startIndex..<i]
      buffer.removeSubrange(buffer.startIndex...i)
      if !line.isEmpty { emit(String(decoding: line, as: UTF8.self)) }
    }
  }

  func finish() {
    lock.lock()
    defer { lock.unlock() }
    if !buffer.isEmpty { emit(String(decoding: buffer, as: UTF8.self)) }
    buffer.removeAll()
  }
}
