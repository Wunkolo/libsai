// SPDX-FileCopyrightText: Copyright (c) 2025 Wunkolo
// SPDX-License-Identifier: MIT

#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "util.hpp"

namespace sai2
{
using namespace sai;

struct CanvasHeader
{
	// "SAI-CANVAS-TYPE0"
	std::array<char, 16> Identifier;

	std::uint8_t Flags0;

	// & 0x7 seems to indicate if thumbnail has transparency
	std::uint8_t CanvasBackgroundFlags;

	std::uint8_t Flags2;
	std::uint8_t Flags3;

	std::uint32_t Width;
	std::uint32_t Height;
	std::uint32_t PrintingResolution;
	std::uint32_t TableCount;
	std::uint32_t SelectedLayer;
	std::uint64_t UnknownA;
	std::uint64_t UnknownB;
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

// ---------------------------------------------------------------------------
// Canvas layer/mask structures
//
// These structures and parsing routines were reverse-engineered from
// SAI Ver.2 (`sai2.exe`). See `sai2-disasm/SUMMARY.md` for the disassembly
// notes these definitions are based on.
// ---------------------------------------------------------------------------

#pragma pack(push, 1)

// Bit flags for LayerDescriptor::LockFlags (+0x35)
// Mapped to sai2 layer-node fields +0x228/+0x22C/+0x230/+0x234 and PSD "lspf"
// bits 0, 1, 2, and 31 (0x80000000).
namespace LayerLockFlags
{
inline constexpr std::uint8_t PreserveOpacity = 0x01; // Layer_LockPxo (+0x228)
inline constexpr std::uint8_t ProtectPainting = 0x02; // Layer_LockPix (+0x22C)
inline constexpr std::uint8_t ProtectMoving   = 0x04; // Layer_LockMov (+0x230)
inline constexpr std::uint8_t ProtectAll      = 0x80; // Layer_LockAll (+0x234)
} // namespace LayerLockFlags

// Bit flags for LayerDescriptor::VisibilityFlags (+0x36)
namespace LayerVisibilityFlags
{
inline constexpr std::uint8_t Visible = 0x01; // Layer_ChangeVis (+0x20B)
// Mark Layer Folder for Visibility Change (SAI1 "vmrk", +0x20C)
inline constexpr std::uint8_t VisibilityMark = 0x80; // Layer_Marking (+0x20C)
} // namespace LayerVisibilityFlags

// Bit flags for LayerDescriptor::StateFlags (+0x37)
namespace LayerStateFlags
{
inline constexpr std::uint8_t ClippingGroup = 0x01; // Layer_ClipGrp (+0x224)
inline constexpr std::uint8_t FolderOpen    = 0x40; // Layer_OpenFolder (+0x20D)
inline constexpr std::uint8_t Selected      = 0x80; // Multi-select checked (+0x20A)
} // namespace LayerStateFlags

// High bit of LayerDescriptor::NameNumber (+0x0C):
// 0             -> BaseName verbatim
// 1..0x7FFFFFFF -> "%s%d"   (e.g. "Layer1")
// bit 31 set    -> "%s(%d)" using (NameNumber & 0x7FFFFFFF) (e.g. "Layer(2)")
inline constexpr std::uint32_t LayerNameNumberParenthesized = 0x80000000u;

// "layr" layer-descriptor blob header (0x38 bytes).
// Followed by a stream of tagged records (tag, size, data) terminated by a
// zero tag. Known tags include "name", "lmsk", "lmor", "lflo", "lfor",
// "mflo", "mfor", "frng", "ceff", "bton", and "ptex".
struct LayerDescriptor
{
	CanvasDataType Type;        // +0x00: "layr"
	std::uint32_t  LayerID;     // +0x04: node+0x200
	// +0x08: node+0x214; linked layer group id (0 = unlinked; PSD 0x0402)
	std::uint32_t  LinkGroupID;
	// +0x0C: node+0x280; auto-name suffix number (see FormatLayerDisplayName)
	std::uint32_t  NameNumber;
	// +0x10: "norm"/"mask"/"lmsk"/"fold"/"patt"/"liwk"/"shap"/"text"/
	//        "ngrd"/"pers"/"grid"/"symm"/"rulr"
	std::uint32_t  LayerTypeTag;
	std::int32_t   OriginX;         // +0x14: node+0x270 (pixel origin X)
	std::int32_t   OriginY;         // +0x18: node+0x274 (pixel origin Y)
	std::int32_t   X;               // +0x1C: tile X (32x32 tiles)
	std::int32_t   Y;               // +0x20: tile Y (32x32 tiles)
	std::uint32_t  Width;           // +0x24: tile width
	std::uint32_t  Height;          // +0x28: tile height
	std::uint32_t  BlendingMode;    // +0x2C: node+0x218
	std::uint32_t  Opacity;         // +0x30: node+0x21C (0..100)
	// +0x34: node+0x209; folder nesting depth (0 = root; max 9 Folder, 10 other)
	std::uint8_t   FolderDepth;
	std::uint8_t   LockFlags;       // +0x35: LayerLockFlags
	std::uint8_t   VisibilityFlags; // +0x36: LayerVisibilityFlags
	std::uint8_t   StateFlags;      // +0x37: LayerStateFlags
};
static_assert(sizeof(LayerDescriptor) == 0x38);

// Layer type codes used by sai2 (tag <-> code mapping from 0x140102190 /
// 0x140102230). Code 4 ("norm") is the default for unknown tags.
enum class LayerType : std::uint8_t
{
	Unknown     = 0,
	Mask        = 1,  // "mask"
	LayerMask   = 2,  // "lmsk"
	Folder      = 3,  // "fold"
	Normal      = 4,  // "norm"
	Pattern     = 5,  // "patt"
	Linework    = 6,  // "liwk"
	Shape       = 7,  // "shap"
	Text        = 8,  // "text"
	NGrid       = 9,  // "ngrd"
	Perspective = 10, // "pers"
	Grid        = 11, // "grid"
	Symmetry    = 12, // "symm"
	Ruler       = 13, // "rulr"
};

// Returns the 4-character tag (little-endian) for a layer type.
std::uint32_t LayerTypeTag(LayerType Type);

// Maps a raw tag (little-endian u32, e.g. TagLE("fold")) to a layer type.
// Unknown tags map to LayerType::Normal, matching sai2's fallback.
LayerType LayerTypeFromTag(std::uint32_t Tag);

// Maps a runtime layer type code (sai2 layer-node field +0x204) to a type.
// Note: this is distinct from LayerDescriptor::FolderDepth (+0x34 / node+0x209).
LayerType LayerTypeFromCode(std::uint8_t Code);

// Returns the 4-character tag name, or "?" for Unknown.
const char* LayerTypeName(LayerType Type);

// ---------------------------------------------------------------------------
// Layer effect / texture records ("frng", "ceff", "bton", "ptex")
// ---------------------------------------------------------------------------

// Effect kind stored in the layer node (+0x254)
enum class LayerEffectType : std::uint8_t
{
	None     = 0,
	Fringe   = 1, // "frng" (loader compares 0x66726E67)
	ColBin   = 2, // "ceff" (loader compares 0x63656666)
	Bintone  = 3, // "bton"
};

// "frng" record: u32 mode tag ("watr" / "vivd"), u16 width, u16 strength
struct FringeEffect
{
	std::uint32_t Mode;     // TagLE("watr") / TagLE("vivd")
	std::uint16_t Width;    // 2..15
	std::uint16_t Strength; // 0..100
};
static_assert(sizeof(FringeEffect) == 8);

// "ceff" record: u32 mode tag ("cbin"), u32 strength, u32 reserved
struct ColBinEffect
{
	std::uint32_t Mode;     // TagLE("cbin")
	std::uint32_t Strength; // 0..100
	std::uint32_t Reserved; // +0x08, unused
};
static_assert(sizeof(ColBinEffect) == 12);

enum class BintoneShape : std::uint8_t
{
	Round   = 0, // "roun" (default)
	Grain   = 1, // "grai"
	Diamond = 2, // "diam"
	Ellipse = 3, // "elli"
	Line    = 4, // "line"
	Square  = 5, // "squa"
	Cross   = 6, // "cros"
};

// "bton" record: u32 magic ("bhti"), u32 shape tag, u32 lpi, i32 angle
struct BintoneEffect
{
	std::uint32_t Magic;    // TagLE("bhti")
	std::uint32_t ShapeTag; // TagLE("grai") etc.
	std::uint32_t Lpi;      // 1..200
	std::int32_t  Angle;    // -180..180
};
static_assert(sizeof(BintoneEffect) == 16);

BintoneShape BintoneShapeFromTag(std::uint32_t ShapeTag);
const char*  BintoneShapeName(BintoneShape Shape);

// "ptex" record: u16 strength, u16 scale, u16 invert, u16 length, UTF-16 path
struct LayerTextureEffect
{
	std::uint16_t  Strength; // 0..100
	std::uint16_t  Scale;    // 10..500
	bool           Invert;   // texture inversion
	std::u16string Path;     // UTF-16 texture name/path
};

bool ParseFringeRecord(std::span<const std::byte> Data, FringeEffect& Out);
bool ParseColBinRecord(std::span<const std::byte> Data, ColBinEffect& Out);
bool ParseBintoneRecord(std::span<const std::byte> Data, BintoneEffect& Out);
bool ParseLayerTextureRecord(
	std::span<const std::byte> Data, LayerTextureEffect& Out
);

// "mask" standalone mask/selection blob header.
// X/Y/Width/Height are 32x32 tile coordinates and tile counts, matching the
// layer descriptor. The actual mask bitmap lives in a separate "mpix" entry
// with the same LayerID; this blob only carries geometry and the origin.
struct MaskHeader
{
	std::uint32_t Version; // +0x00: fixed 1 (standalone mask LayerID=1; ignored on read)
	std::int32_t  X;       // +0x04: tile X
	std::int32_t  Y;       // +0x08: tile Y
	std::uint32_t Width;   // +0x0C: tile width
	std::uint32_t Height;  // +0x10: tile height
};
static_assert(sizeof(MaskHeader) == 0x14);

// "morg"/"lmor" record payload: mask origin as two i32 pixel offsets (node+0x270)
struct MaskOrigin
{
	std::int32_t X;
	std::int32_t Y;
};
static_assert(sizeof(MaskOrigin) == 8);

#pragma pack(pop)

struct MaskRecord
{
	// Expected to be "morg"
	std::uint32_t Tag;
	std::uint32_t Size;
	// Inline payload (Size bytes)
	std::span<const std::byte> Data;
};

struct MaskBlob
{
	MaskHeader              Header;
	std::vector<MaskRecord> Records;
	// Parsed "morg" origin (node+0x270), if the record is present
	bool       HasOrigin = false;
	MaskOrigin Origin{};
	// Optional trailing u32 if present after zero tag (standard 40-byte mask
	// blobs end at the zero tag with 0 bytes of 4-byte alignment padding)
	std::uint32_t Tail;
};

// Tagged record following a "layr" header
struct LayerRecord
{
	std::uint32_t Tag;
	std::span<const std::byte> Data;
};

// Parses a "layr" canvas entry. `LayerRecords` receives the tagged records
// that follow the fixed descriptor header.
bool ParseLayerDescriptor(
	std::span<const std::byte> Blob, LayerDescriptor& Out,
	std::span<const std::byte>* LayerRecords = nullptr
);

// Splits a "layr" tagged-record stream ("name", "lmsk", "lmor", ...) into
// records. The zero-tag terminator is not included.
bool ParseLayerRecords(
	std::span<const std::byte> Data, std::vector<LayerRecord>& Out
);

// "lmsk" layer-mask record (24 bytes):
// {u32 MaskID; i32 X; i32 Y; u32 Width; u32 Height;
//  u8 DefaultOpaque; u8 Enabled; u8 Linked; u8 Reserved}
// X/Y/Width/Height are 32x32 tile coordinates and tile counts. MaskID matches
// the separate "mpix" entry that stores the 1-channel mask bitmap.
// Flags map to mask node fields +0x238 (default opaque/reveal-all outside tile
// bounds, PSD default color 0xFF vs 0x00), +0x23C (enabled in compositing,
// !(PSD flags & 0x02)), and +0x240 (linked to parent layer, !(PSD flags & 0x01)).
struct LayerMask
{
	std::uint32_t LayerID;       // +0x00: mask node id (matches "mpix")
	std::int32_t  X;             // +0x04: tile X
	std::int32_t  Y;             // +0x08: tile Y
	std::uint32_t Width;         // +0x0C: tile width
	std::uint32_t Height;        // +0x10: tile height
	std::uint8_t  DefaultOpaque; // +0x14: node+0x238 != 0 (0=transparent, 1=opaque)
	std::uint8_t  Enabled;       // +0x15: node+0x23C != 0 (applied in compositing)
	std::uint8_t  Linked;        // +0x16: node+0x240 != 0 (linked to parent layer)
	std::uint8_t  Reserved;      // +0x17: 0
};
static_assert(sizeof(LayerMask) == 24);

bool ParseLayerMask(std::span<const std::byte> Data, LayerMask& Out);

// Parses a "lmor" layer-mask origin record (8 bytes: two i32 pixel offsets,
// stored at mask node+0x270).
bool ParseLayerMaskOrigin(std::span<const std::byte> Data, MaskOrigin& Out);

// Convenience wrapper around ParseLayerMask that extracts the mask LayerID.
bool ParseLayerMaskIds(
	std::span<const std::byte> LmskData, std::vector<std::uint32_t>& Out
);

// Decodes a "name" record: u16 length in UTF-16 code units followed by the
// UTF-16LE code units (optionally padded to 4-byte alignment).
bool ParseLayerName(
	std::span<const std::byte> NameData, std::u16string& Out
);

// Formats a layer's display name by combining the base name from the "name"
// record with LayerDescriptor::NameNumber (sai2 FUN_14010BE30):
// - NameNumber == 0: returns BaseName unchanged
// - 1..0x7FFFFFFF:   returns BaseName + decimal(NameNumber) ("%s%d")
// - bit 31 set:      returns BaseName + "(" + decimal(N) + ")" ("%s(%d)")
std::u16string FormatLayerDisplayName(
	std::u16string_view BaseName, std::uint32_t NameNumber
);

// "lflo"/"mflo" floating-region record (20 bytes):
// {u32 FloatingID; i32 X; i32 Y; u32 Width; u32 Height}
// The FloatingID matches the `fpix` canvas entry that stores the floating
// pixels (see SUMMARY.md section 12.7).
struct FloatingRegion
{
	std::uint32_t LayerID; // Floating pixel node id
	std::int32_t  X;
	std::int32_t  Y;
	std::uint32_t Width;
	std::uint32_t Height;
};
static_assert(sizeof(FloatingRegion) == 20);

// "lfor"/"mfor" floating-origin record (8 bytes): two i32 values.
struct FloatingOrigin
{
	std::int32_t X;
	std::int32_t Y;
};
static_assert(sizeof(FloatingOrigin) == 8);

bool ParseFloatingRegion(
	std::span<const std::byte> Data, FloatingRegion& Out
);

bool ParseFloatingOrigin(
	std::span<const std::byte> Data, FloatingOrigin& Out
);

// Row-strip segment of a "lpix"/"fpix"/"mpix" blob.
// Control word layout: {u8 0xFF, u8 (Type << 4) | Nibble}
enum class PixelSegmentType : std::uint8_t
{
	Skip  = 0x00, // u16 skip: advance N+1 transparent pixels
	Color = 0x50, // 8-byte color (16bpc channels): one pixel
	Data  = 0xA0, // u16 size + size-byte RLE strip (1024 pixels)
	End   = 0xF0, // End of row
};

struct PixelRowSegment
{
	PixelSegmentType Type;
	// Low nibble of the control word (position/validation tag)
	std::uint8_t Nibble;
	// Skip count for Skip segments, payload size for Data segments
	std::uint16_t Size;
	// Payload for Color (8 bytes) and Data (Size bytes) segments
	std::span<const std::byte> Payload;
};

// Splits one row strip of a pixel blob into segments. The row span must cover
// exactly one row from the blob's row stream. `ColorBytes` is the byte size of
// a Color segment payload: 8 for RGBA 16bpc layer pixels, 2 for single-channel
// 16bpc mask pixels.
bool ParsePixelRowSegments(
	std::span<const std::byte> Row, std::vector<PixelRowSegment>& Out,
	std::uint8_t ColorBytes = 8
);

// Infers the row count of a pixel blob from the row-size table
// (sum(row sizes) must match the payload length).
bool GuessPixelBlobHeight(
	std::span<const std::byte> Blob, std::uint32_t& OutHeight
);

// Decodes a Data-segment RLE strip into BGRA pixels.
// Returns an empty vector if the strip cannot be decoded.
std::vector<std::byte> DecodePixelSegment(
	std::span<const std::byte> Payload, std::uint32_t PixelCount = 1024,
	std::uint8_t Channels = 4,
	std::span<const std::uint32_t> PreviousRow = {}
);

// Parses a "mask" canvas entry.
// Layout: MaskHeader, then records {u32 tag; u32 size; size bytes payload}
// terminated by a zero tag, optionally followed by a trailing u32.
bool ParseMaskBlob(std::span<const std::byte> Blob, MaskBlob& Out);

// Parsed "lpix"/"fpix"/"mpix" pixel blob.
// The blob is a u32 blob-type followed by a u32 row-size table with `Height`
// entries (the surrounding layer's Height) and the per-row payload stream.
struct PixelBlob
{
	BlobDataType                   Type;     // Raw or DeltaPixelsCompressed
	std::span<const std::uint32_t> RowSizes; // Height entries
	std::span<const std::byte>     Rows;     // Row payload stream
};

bool ParsePixelBlob(
	std::span<const std::byte> Blob, std::uint32_t Height, PixelBlob& Out
);

// Pixel blobs ("lpix"/"fpix"/"mpix") store a grid of 32x32 tiles:
// - `Height` tile rows, one row stream each
// - each row stream covers `Width` tile columns
// - 0x00 segments skip N+1 transparent tiles
// - 0x50 segments paint one uniform-color tile
// - 0xA0 segments carry one 1024-pixel (32x32) tile
constexpr std::uint32_t PixelTileSize   = 32;
constexpr std::uint32_t PixelTilePixels = PixelTileSize * PixelTileSize;

// Detects the channel count of a pixel blob:
// 4 = RGBA 16bpc layer pixels, 1 = single-channel 16bpc mask pixels.
std::uint8_t DetectPixelBlobChannels(std::span<const std::byte> Blob);

// Infers the tile-column count of a pixel blob: every row stream must end at
// the same tile column. Useful for "mpix" entries that have no layer bounds.
bool GuessPixelTileWidth(
	std::span<const std::byte> Blob, std::uint32_t Height,
	std::uint32_t& OutWidth
);

// Decodes a pixel blob into a BGRA8 image whose size is
// (TileWidth * 32) x (TileHeight * 32). Pass Channels = 0 to auto-detect.
bool DecodePixelBlobToBGRA(
	std::span<const std::byte> Blob, std::uint32_t TileWidth,
	std::uint32_t TileHeight, std::vector<std::byte>& OutBGRA,
	std::uint8_t Channels = 0
);

} // namespace sai2
