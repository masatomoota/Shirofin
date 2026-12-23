#!/usr/bin/swift
// SPDX-License-Identifier: GPL-2.0-or-later

import CoreGraphics
import Foundation
import ImageIO

struct CheckFailure: Error {
    let message: String
}

func iconutil(_ format: String, input: URL, output: URL) throws {
    let process = Process()
    process.executableURL = URL(fileURLWithPath: "/usr/bin/iconutil")
    process.arguments = ["--convert", format, "--output", output.path, input.path]
    try process.run()
    process.waitUntilExit()
    guard process.terminationStatus == 0 else {
        throw CheckFailure(message: "iconutil could not convert \(input.path) to \(format)")
    }
}

func pixels(_ url: URL, side: Int) throws -> Data {
    guard let source = CGImageSourceCreateWithURL(url as CFURL, nil),
          let image = CGImageSourceCreateImageAtIndex(source, 0, nil) else {
        throw CheckFailure(message: "Missing or unreadable icon frame: \(url.path)")
    }
    guard image.width == side, image.height == side else {
        throw CheckFailure(message: "\(url.path) has size \(image.width)×\(image.height), expected \(side)×\(side)")
    }
    // Normalize color, alpha and pixel layout independently of the PNG encoding.
    guard let colorSpace = CGColorSpace(name: CGColorSpace.sRGB),
          let context = CGContext(data: nil, width: side, height: side, bitsPerComponent: 8,
                                  bytesPerRow: side * 4, space: colorSpace,
                                  bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue | CGBitmapInfo.byteOrder32Big.rawValue),
          let buffer = context.data else {
        throw CheckFailure(message: "Could not allocate a pixel buffer for \(url.path)")
    }
    context.setBlendMode(.copy)
    context.draw(image, in: CGRect(x: 0, y: 0, width: side, height: side))
    return Data(bytes: buffer, count: side * context.bytesPerRow)
}

func checkSmallIconContrast(_ pixels: Data, side: Int, name: String) throws {
    // Landmarks from the 64-unit SVG, also checked by m-home/test-icon.ps1.
    func offset(_ x: Int, _ y: Int) -> Int {
        (y * side / 64 * side + x * side / 64) * 4
    }
    let eye = offset(34, 38)
    let forehead = offset(26, 36)
    guard pixels[eye] <= 90, pixels[eye + 1] <= 110, pixels[eye + 2] <= 150, pixels[eye + 3] >= 200,
          pixels[forehead..<(forehead + 4)].allSatisfy({ $0 >= 224 }) else {
        throw CheckFailure(message: "dolphin.icns frame \(name) lacks a dark eye or white forehead")
    }
}

func checkIcon(in app: URL, sources: URL) throws {
    let contents = app.appendingPathComponent("Contents", isDirectory: true)
    let plist = try Data(contentsOf: contents.appendingPathComponent("Info.plist"))
    let info = try PropertyListSerialization.propertyList(from: plist, format: nil) as? [String: Any]
    guard info?["CFBundleIconFile"] as? String == "dolphin.icns" else {
        throw CheckFailure(message: "Info.plist must declare dolphin.icns as CFBundleIconFile")
    }

    let files = FileManager.default
    let work = files.temporaryDirectory.appendingPathComponent("dolphin-icon-\(UUID().uuidString)", isDirectory: true)
    try files.createDirectory(at: work, withIntermediateDirectories: false)
    defer { try? files.removeItem(at: work) }

    let sourceSet = work.appendingPathComponent("source.iconset", isDirectory: true)
    let expected = work.appendingPathComponent("expected.iconset", isDirectory: true)
    let actual = work.appendingPathComponent("actual.iconset", isDirectory: true)
    let frames = [16, 32, 128, 256, 512].flatMap { points in
        [(name: "icon_\(points)x\(points).png", pixels: points),
         (name: "icon_\(points)x\(points)@2x.png", pixels: points * 2)]
    }

    try files.createDirectory(at: sourceSet, withIntermediateDirectories: false)
    for frame in frames {
        let platform = frame.pixels <= 256 ? "windows" : "macos"
        let source = sources.appendingPathComponent("\(platform)/icons/\(frame.pixels)-apps-org.kde.dolphin.png")
        try files.copyItem(at: source, to: sourceSet.appendingPathComponent(frame.name))
    }
    // Round-trip the sources to account for iconutil's legacy 16/32-point encoding.
    let reference = work.appendingPathComponent("source.icns")
    try iconutil("icns", input: sourceSet, output: reference)
    try iconutil("iconset", input: reference, output: expected)
    try iconutil("iconset", input: contents.appendingPathComponent("Resources/dolphin.icns"), output: actual)

    for frame in frames {
        let referencePixels = try pixels(expected.appendingPathComponent(frame.name), side: frame.pixels)
        let actualPixels = try pixels(actual.appendingPathComponent(frame.name), side: frame.pixels)
        guard actualPixels == referencePixels else {
            throw CheckFailure(message: "dolphin.icns frame \(frame.name) differs from the \(frame.pixels) px source")
        }
        if frame.pixels <= 32 {
            try checkSmallIconContrast(actualPixels, side: frame.pixels, name: frame.name)
        }
    }
    print("PASS \(app.path): \(frames.count) ICNS frames match the Dolphin icon sources")
}

guard CommandLine.arguments.count == 2 else {
    FileHandle.standardError.write(Data("Usage: test_macos_icon.swift <Dolphin.app>\n".utf8))
    exit(2)
}
let app = URL(fileURLWithPath: CommandLine.arguments[1], isDirectory: true)
do {
    let sources = URL(fileURLWithPath: #filePath).deletingLastPathComponent().deletingLastPathComponent()
        .appendingPathComponent("src", isDirectory: true)
    try checkIcon(in: app, sources: sources)
} catch {
    let message = (error as? CheckFailure)?.message ?? error.localizedDescription
    FileHandle.standardError.write(Data("FAIL \(app.path): \(message)\n".utf8))
    exit(1)
}
