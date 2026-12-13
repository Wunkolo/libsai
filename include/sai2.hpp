// SPDX-FileCopyrightText: Copyright (c) 2025 Wunkolo
// SPDX-License-Identifier: MIT

#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <span>

#include "util.hpp"

namespace sai2
{
using namespace sai;

enum class CanvasColorMode : std::uint8_t
{
	Rgb       = 0, // 16-bit/ch BGRA (4 ch, 8 B/px, 0x2000 B/32x32 tile)
	Grayscale = 1, // 16-bit/ch Gray+Alpha (2 ch, 4 B/px, 0x1000 B/32x32 tile)
};

enum class CanvasSizeUnit : std::uint8_t
{
	Pixels = 0, // 0 decimal places
	Inches = 1, // 3 decimal places
	Cm     = 2, // 2 decimal places
	Mm     = 3, // 1 decimal place
};

enum class CanvasResolutionUnit : std::uint8_t
{
	PixelsPerInch = 0, // dpi (0 decimal places)
	PixelsPerCm   = 1, // dpcm (1 decimal place)
};

const char* CanvasColorModeName(CanvasColorMode Mode);
const char* CanvasSizeUnitName(CanvasSizeUnit Unit);
const char* CanvasResolutionUnitName(CanvasResolutionUnit Unit);

struct CanvasHeader
{
	// "SAI-CANVAS-TYPE0"
	std::array<char, 16> Identifier;

	// +0x10: canvas color mode (0 = RGB, 1 = Grayscale; validated <= 1)
	CanvasColorMode ColorMode;

	// +0x11: low 3 bits: 0 = transparent canvas, 1 = opaque canvas;
	// high nibble: backdrop style (transparent 0x00..0x40; opaque 0x01 white,
	// 0x11 black, 0x21 custom CanvasBackgroundColor)
	std::uint8_t CanvasBackgroundFlags;

	// +0x12: canvas size display unit (0..3; > 3 resets to Pixels)
	CanvasSizeUnit SizeUnit;
	// +0x13: printing resolution display unit (0..1; > 1 resets to PixelsPerInch)
	CanvasResolutionUnit ResolutionUnit;

	std::uint32_t Width;
	std::uint32_t Height;
	// +0x1C: 16.16 fixed-point pixels/cm regardless of ResolutionUnit
	// (default 72 dpi = 72 / 2.54 * 65536 = 0x001C58B1; max 0x27100000 = 10000 px/cm)
	std::uint32_t PrintingResolution;
	std::uint32_t TableCount;
	std::uint32_t SelectedLayer;
	// +0x28..+0x37: active ruler / selection-source layer IDs (0 = none)
	std::uint32_t ActivePerspectiveLayerID; // +0x28: active "pers" layer (also "vaid" in rsel)
	std::uint32_t SelectionSourceLayerID;   // +0x2C: "Selection Source" (Layer_ExtSrc) layer
	std::uint32_t ActiveGridLayerID;        // +0x30: active "grid" layer (also "pgid" in rsel)
	std::uint32_t ActiveSymmetryLayerID;    // +0x34: active "symm" layer (also "syid" in rsel)
	std::uint32_t CanvasBackgroundColor;

	// "norm"/"vivd"/"deep"/"mult"/"ver1"
	std::uint32_t LayerEffectColor;
};
static_assert(sizeof(CanvasHeader) == 64);

enum class CanvasDataType : std::uint32_t
{
	// History data
	History = TagLE("hist"),

	// jpeg-encoded thumbnails
	ThumbnailLossy = TagLE("thum"),
	// delta-compressed thumbnails
	ThumbnailLossless = TagLE("intg"),

	// Layer descriptor
	Layer = TagLE("layr"),
	// Standalone mask not associated with a layer
	// such as with the selection-pen(the "blue" mask)
	Mask = TagLE("mask"),
	// Layer data
	LayerPixels   = TagLE("lpix"),
	FPixels       = TagLE("fpix"), // Folder pixels?
	MaskPixels    = TagLE("mpix"),
	LayerLinework = TagLE("liwk"),
	Shape         = TagLE("shap"),
	// Rulers/guides
	Perspective = TagLE("pers"),
	Text        = TagLE("text"),
	Grid        = TagLE("grid"),
	Symmetry    = TagLE("symm"),
};

struct CanvasEntry
{
	CanvasDataType Type;
	std::uint32_t  LayerID;
	std::uint64_t  BlobsOffset; // Absolute file offset
};
static_assert(sizeof(CanvasEntry) == 16);

// Canvases 512x512 or larger will use the jssf format, smaller canvases will
// use the delta-compressed format
enum class BlobDataType : std::uint32_t
{
	// Raw
	Raw = TagLE("raw\0"),
	// Delta-compressed pixel stream with an additional "RLE" compression
	DeltaPixelsCompressed = TagLE("dpcm"),
	// Older image format used for thumbnails, based on JPEG
	Jssf = TagLE("jssf"),
};

struct BlobLayr
{
	std::uint32_t LayerID;
	std::uint32_t Unknown;
	std::uint32_t UnknownOne;
	std::uint32_t BlendingMode;
	std::uint32_t UnknownB;
	std::uint32_t UnknownC;
	std::uint32_t UnknownD;
	std::uint32_t UnknownE;
	std::uint32_t UnknownF;
	std::uint32_t UnknownG;
	std::uint32_t MaskBlendingMode;
	std::uint32_t UnknownI;
	std::uint32_t UnknownJ;
};

struct BlobHist
{
	char16_t      HistIdentifier[32];
	char8_t       HistHash[16];
	std::uint32_t Revision;
};

// Return false to break iteration
using CanvasDataProcT = bool(
	const sai2::CanvasHeader& Header, const sai2::CanvasEntry& TableEntry,
	std::span<const std::byte> Bytes
);

bool IterateCanvasData(
	const std::span<const std::byte>     FileData,
	const std::function<CanvasDataProcT> CanvasDataProc
);

std::size_t UnpackDeltaRLE16(
	std::span<const std::byte> Compressed, std::span<std::int16_t> Decompressed,
	std::uint32_t PixelCount, std::uint8_t OutputChannels,
	std::uint8_t InputChannels
);

// This looks kind of like the "Up" png-filter seen here:
// http://www.libpng.org/pub/png/spec/1.2/PNG-Filters.html
uint32_t DeltaUnpackRow16Bpc(
	uint32_t* Dest8Bpc, const std::uint32_t* PreviousRow8Bpc,
	const std::uint64_t* DeltaEncoded16Bpc, const std::uint32_t PixelCount
);

// Extracts a JSSF table entry into a standard jpeg stream
// Returns (Jpeg Data, Width, Height).
// Returns (null,0,0) if an error has occurred.
std::tuple<std::vector<std::byte>, std::uint32_t, std::uint32_t>
	ExtractJssfToJpeg(std::span<const std::byte> JssfTableData);

// Extracts a DPCM table entry into BGRA pixels
// Returns (BGRA Data, Width, Height).
// Returns (null,0,0) if an error has occurred.
std::tuple<std::vector<std::byte>, std::uint32_t, std::uint32_t>
	ExtractDpcmToBGRA(
		const CanvasHeader& Header, std::span<const std::byte> JssfTableData
	);

} // namespace sai2