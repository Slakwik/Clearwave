import AVFoundation

private enum PeakError: LocalizedError {
    case analysis(String), invalidSettings, length, limit
    var errorDescription: String? {
        switch self {
        case .analysis(let detail): return "Не удалось измерить громкость и пики. " + detail
        case .invalidSettings: return "Проверьте усиление и потолок лимитера."
        case .length: return "После ограничения пиков изменилась длина аудиозаписи."
        case .limit: return "Превышен заданный потолок True Peak. Уменьшите усиление."
        }
    }
}

// Read the summary of the actual decoded signal. Padding lets the true-peak
// interpolator see the final samples, including abrupt stops at the last frame.
func measureMaster(_ url: URL) throws -> (lufs: Double, peak: Double) {
    try Task.checkCancellation()
    let proc = Process(), pipe = Pipe()
    proc.executableURL = URL(fileURLWithPath: "/opt/homebrew/bin/ffmpeg")
    proc.arguments = ["-nostdin", "-hide_banner", "-nostats", "-filter_threads", "1",
                      "-threads", "1", "-i", url.path, "-map", "0:a:0", "-vn", "-sn", "-dn",
                      "-af", "apad=pad_len=64,ebur128=peak=true:framelog=quiet", "-f", "null", "-"]
    proc.qualityOfService = .utility
    proc.standardError = pipe
    try proc.run()
    var tail = Data()
    while true {
        let data = pipe.fileHandleForReading.availableData
        if data.isEmpty { break }
        tail.append(data)
        if tail.count > 16384 { tail.removeFirst(tail.count - 16384) }
        if Task.isCancelled && proc.isRunning { proc.terminate() }
    }
    proc.waitUntilExit()
    try Task.checkCancellation()
    let log = String(decoding: tail, as: UTF8.self)
    guard proc.terminationStatus == 0, let summary = log.range(of: "Summary:", options: .backwards) else {
        throw PeakError.analysis(String(log.suffix(180)))
    }
    var lufs: Double?, peak: Double?
    for line in log[summary.upperBound...].split(separator: "\n") {
        let fields = line.split(whereSeparator: { $0.isWhitespace })
        guard fields.count >= 2 else { continue }
        if fields[0] == "I:" { lufs = Double(fields[1]) }
        if fields[0] == "Peak:" { peak = Double(fields[1]) }
    }
    guard let i = lufs, let tp = peak, i.isFinite || i == -.infinity, tp.isFinite || tp == -.infinity else {
        throw PeakError.analysis("Нет данных EBU R128.")
    }
    return (i, tp)
}

// EBU R128's text summary rounds dBTP to tenths. Reserve half a display unit.
private func belowCeiling(_ peak: Double, _ ceiling: Double) -> Bool {
    peak + 0.051 <= ceiling
}

private func writeLevel(_ input: URL, _ destination: URL, _ gain: Double,
                        _ limit: Double? = nil, useFloat: Bool = false) throws {
    try Task.checkCancellation()
    let file = try AVAudioFile(forReading: input)
    let rate = Int(file.processingFormat.sampleRate)
    guard file.length > 0, (1...2).contains(file.processingFormat.channelCount),
          rate >= 22050 else { throw AudioError.unsupported }
    var chain = ["volume=\(pow(10, gain / 20)):precision=double"]
    if let limit {
        // Stereo-linked lookahead at 4x sample rate. Disable auto-makeup,
        // compensate latency, flush the delay line, then trim in source frames.
        let amplitude = pow(10, (limit - 0.13) / 20)
        chain += ["apad=pad_len=\(rate / 40)",
                  "aresample=\(4 * rate):filter_size=48",
                  "alimiter=limit=\(amplitude):level=0:latency=1:attack=5:release=100",
                  "aresample=\(rate):filter_size=48:cutoff=0.998",
                  "atrim=end_sample=\(file.length)"]
    }
    try ffmpeg(["-filter_threads", "1", "-threads", "1", "-i", input.path,
                "-map", "0:a:0", "-map_metadata", "-1", "-af", chain.joined(separator: ","),
                "-c:a", useFloat ? "pcm_f32le" : "pcm_s24le", destination.path])
    try Task.checkCancellation()
    let result = try AVAudioFile(forReading: destination)
    guard result.length == file.length, result.processingFormat.sampleRate == file.processingFormat.sampleRate,
          result.processingFormat.channelCount == file.processingFormat.channelCount else {
        throw PeakError.length
    }
}

func finishMaster(_ input: URL, _ destination: URL, _ gainDB: Double, _ ceilingDB: Double,
                  _ progress: (Double) -> Void) throws {
    guard (-60...36).contains(gainDB), (-23...0).contains(ceilingDB) else { throw PeakError.invalidSettings }
    let dir = destination.deletingLastPathComponent()
    let fm = FileManager.default
    let stage = dir.appendingPathComponent(UUID().uuidString + ".wav")
    let final = dir.appendingPathComponent(UUID().uuidString + ".wav")
    defer { for file in [stage, final] { try? fm.removeItem(at: file) } }
    // Leave the original spectrum alone if the signal already has headroom.
    let before = try measureMaster(input)
    progress(0.20)
    let limited = !belowCeiling(before.peak + gainDB, ceilingDB)
    try writeLevel(input, stage, gainDB, limited ? ceilingDB : nil, useFloat: limited)
    progress(0.65)
    let after = try measureMaster(stage)
    progress(0.85)
    let trim = belowCeiling(after.peak, ceilingDB) ? 0 : ceilingDB - after.peak - 0.15
    if limited || trim < 0 {
        try writeLevel(stage, final, trim)
        if trim < 0 {
            let check = try measureMaster(final)
            guard belowCeiling(check.peak, ceilingDB) else { throw PeakError.limit }
        }
        try fm.moveItem(at: final, to: destination)
    } else {
        try fm.moveItem(at: stage, to: destination)
    }
    progress(1)
}

func exportMaster(_ input: URL, _ source: URL, _ dest: URL, _ ceilingDB: Double,
                  _ progress: (Double) -> Void) throws -> String {
    guard (-23...0).contains(ceilingDB) else { throw PeakError.invalidSettings }
    let fm = FileManager.default
    let dir = dest.deletingLastPathComponent()
    var gain = 0.0
    var start = 0.0
    // Each attempt starts from the same uncompressed master. Never recompress MP3.
    for attempt in 0..<4 {
        try Task.checkCancellation()
        let temp = dir.appendingPathComponent(UUID().uuidString + ".mp3")
        let attenuated = dir.appendingPathComponent(UUID().uuidString + ".wav")
        defer { for file in [temp, attenuated] { try? fm.removeItem(at: file) } }
        if gain < 0 { try writeLevel(input, attenuated, gain, useFloat: true) }
        try encode(gain < 0 ? attenuated : input, source, temp)
        progress(start + 0.40 * (1 - start))
        let actual = try measureMaster(temp)
        if belowCeiling(actual.peak, ceilingDB) {
            try Task.checkCancellation()
            try fm.moveItem(at: temp, to: dest)
            progress(1)
            if actual.peak == -.infinity { return "Тишина • −∞ dBTP" }
            let stats = String(format: "%.1f LUFS • %.1f dBTP", actual.lufs, actual.peak)
            return gain < 0 ? stats + String(format: " • коррекция %.1f дБ", gain) : stats
        }
        gain += ceilingDB - actual.peak - [0.18, 0.40, 0.90, 1.5][attempt]
        start += 0.65 * (1 - start)
        progress(start)
    }
    throw PeakError.limit
}
