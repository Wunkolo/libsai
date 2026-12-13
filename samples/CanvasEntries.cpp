#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <sai2.hpp>

namespace
{
struct LayerInfo
{
	std::uint32_t              Width  = 0;
	std::uint32_t              Height = 0;
	std::vector<std::uint32_t> MaskIds;
};

std::string Utf16ToUtf8(std::u16string_view Text)
{
	std::string Result;
	Result.reserve(Text.size());
	for( std::size_t i = 0; i < Text.size(); ++i )
	{
		char32_t Codepoint = Text[i];
		if( Codepoint >= 0xD800 && Codepoint <= 0xDBFF
			&& (i + 1) < Text.size() )
		{
			const char32_t LowSurrogate = Text[i + 1];
			if( LowSurrogate >= 0xDC00 && LowSurrogate <= 0xDFFF )
			{
				Codepoint = 0x10000 + ((Codepoint - 0xD800) << 10)
							+ (LowSurrogate - 0xDC00);
				++i;
			}
		}

		if( Codepoint < 0x80 )
		{
			Result.push_back(char(Codepoint));
		}
		else if( Codepoint < 0x800 )
		{
			Result.push_back(char(0xC0 | (Codepoint >> 6)));
			Result.push_back(char(0x80 | (Codepoint & 0x3F)));
		}
		else if( Codepoint < 0x10000 )
		{
			Result.push_back(char(0xE0 | (Codepoint >> 12)));
			Result.push_back(char(0x80 | ((Codepoint >> 6) & 0x3F)));
			Result.push_back(char(0x80 | (Codepoint & 0x3F)));
		}
		else
		{
			Result.push_back(char(0xF0 | (Codepoint >> 18)));
			Result.push_back(char(0x80 | ((Codepoint >> 12) & 0x3F)));
			Result.push_back(char(0x80 | ((Codepoint >> 6) & 0x3F)));
			Result.push_back(char(0x80 | (Codepoint & 0x3F)));
		}
	}
	return Result;
}

const char* BlobTypeName(sai2::BlobDataType Type)
{
	switch( Type )
	{
	case sai2::BlobDataType::Raw:
		return "raw";
	case sai2::BlobDataType::DeltaPixelsCompressed:
		return "dpcm";
	case sai2::BlobDataType::Jssf:
		return "jssf";
	default:
		return "?";
	}
}
} // namespace

int main(int argc, char* argv[])
{
	setbuf(stdout, nullptr);

	if( argc == 2 && std::string_view(argv[1]) == "--selftest" )
	{
		const std::array<std::byte, 8> FringeBytes = {
			std::byte{'w'}, std::byte{'a'}, std::byte{'t'}, std::byte{'r'},
			std::byte{2},   std::byte{0},   std::byte{100}, std::byte{0}};
		const std::array<std::byte, 12> ColBinBytes = {
			std::byte{'c'}, std::byte{'b'}, std::byte{'i'}, std::byte{'n'},
			std::byte{80},  std::byte{0},   std::byte{0},   std::byte{0},
			std::byte{0},   std::byte{0},   std::byte{0},   std::byte{0}};
		const std::array<std::byte, 16> BintoneBytes = {
			std::byte{'b'}, std::byte{'h'}, std::byte{'t'},  std::byte{'i'},
			std::byte{'g'}, std::byte{'r'}, std::byte{'a'},  std::byte{'i'},
			std::byte{60},  std::byte{0},   std::byte{0},    std::byte{0},
			std::byte{0xF4}, std::byte{0xFF}, std::byte{0xFF},
			std::byte{0xFF}};
		const std::array<std::byte, 16> TextureBytes = {
			std::byte{75},  std::byte{0},   std::byte{150}, std::byte{0},
			std::byte{1},   std::byte{0},   std::byte{2},   std::byte{0},
			std::byte{'t'}, std::byte{0},   std::byte{'x'}, std::byte{0},
			std::byte{0},   std::byte{0},   std::byte{0},   std::byte{0}};

		sai2::FringeEffect       Fringe{};
		sai2::ColBinEffect       ColBin{};
		sai2::BintoneEffect      Bintone{};
		sai2::LayerTextureEffect Texture{};

		const bool FringeOk
			= sai2::ParseFringeRecord(FringeBytes, Fringe);
		const bool ColBinOk
			= sai2::ParseColBinRecord(ColBinBytes, ColBin);
		const bool BintoneOk
			= sai2::ParseBintoneRecord(BintoneBytes, Bintone);
		const bool TextureOk
			= sai2::ParseLayerTextureRecord(TextureBytes, Texture);

		std::printf(
			"fringe=%d mode=%.4s width=%u strength=%u\n", FringeOk,
			reinterpret_cast<const char*>(&Fringe.Mode), Fringe.Width,
			Fringe.Strength
		);
		std::printf(
			"colbin=%d mode=%.4s strength=%u\n", ColBinOk,
			reinterpret_cast<const char*>(&ColBin.Mode), ColBin.Strength
		);
		std::printf(
			"bintone=%d shape=%s lpi=%u angle=%d\n", BintoneOk,
			sai2::BintoneShapeName(
				sai2::BintoneShapeFromTag(Bintone.ShapeTag)
			),
			Bintone.Lpi, Bintone.Angle
		);
		std::printf(
			"ptex=%d strength=%u scale=%u invert=%u path=\"%s\"\n",
			TextureOk, Texture.Strength, Texture.Scale,
			unsigned(Texture.Invert), Utf16ToUtf8(Texture.Path).c_str()
		);

		const std::array<std::byte, 40> MaskBytes = {
			// header: version 1, tile pos (8,14), tile size 50x52
			std::byte{1},  std::byte{0},  std::byte{0},  std::byte{0},
			std::byte{8},  std::byte{0},  std::byte{0},  std::byte{0},
			std::byte{14}, std::byte{0},  std::byte{0},  std::byte{0},
			std::byte{50}, std::byte{0},  std::byte{0},  std::byte{0},
			std::byte{52}, std::byte{0},  std::byte{0},  std::byte{0},
			// "morg" size 8, origin (-3, 7)
			std::byte{'m'}, std::byte{'o'}, std::byte{'r'}, std::byte{'g'},
			std::byte{8},   std::byte{0},   std::byte{0},   std::byte{0},
			std::byte{0xFD}, std::byte{0xFF}, std::byte{0xFF},
			std::byte{0xFF}, std::byte{7},  std::byte{0},   std::byte{0},
			std::byte{0},
			// zero tag
			std::byte{0},   std::byte{0},   std::byte{0},   std::byte{0}};

		sai2::MaskBlob Mask{};
		const bool     MaskOk = sai2::ParseMaskBlob(MaskBytes, Mask);
		std::printf(
			"mask=%d pos=(%d,%d) tiles=%ux%u px=%ux%u origin=(%d,%d)\n",
			MaskOk, Mask.Header.X, Mask.Header.Y, Mask.Header.Width,
			Mask.Header.Height, Mask.Header.Width * sai2::PixelTileSize,
			Mask.Header.Height * sai2::PixelTileSize, Mask.Origin.X,
			Mask.Origin.Y
		);

		const std::array<std::byte, 24> LmskBytes = {
			// id=0x25, tile pos (13,12), tile size 33x28,
			// flags: defaultOpaque=1, enabled=1, linked=1, reserved=0
			std::byte{0x25}, std::byte{0}, std::byte{0}, std::byte{0},
			std::byte{13},   std::byte{0}, std::byte{0}, std::byte{0},
			std::byte{12},   std::byte{0}, std::byte{0}, std::byte{0},
			std::byte{33},   std::byte{0}, std::byte{0}, std::byte{0},
			std::byte{28},   std::byte{0}, std::byte{0}, std::byte{0},
			std::byte{1},    std::byte{1}, std::byte{1}, std::byte{0}};
		const std::array<std::byte, 8> LmorBytes = {
			// origin (-4, 9)
			std::byte{0xFC}, std::byte{0xFF}, std::byte{0xFF}, std::byte{0xFF},
			std::byte{9},    std::byte{0},    std::byte{0},    std::byte{0}};

		sai2::LayerMask            LayerMask{};
		sai2::MaskOrigin           LayerMaskOrigin{};
		std::vector<std::uint32_t> LayerMaskIds;
		const bool LmskOk = sai2::ParseLayerMask(LmskBytes, LayerMask);
		const bool LmorOk
			= sai2::ParseLayerMaskOrigin(LmorBytes, LayerMaskOrigin);
		const bool LmskIdsOk
			= sai2::ParseLayerMaskIds(LmskBytes, LayerMaskIds);
		std::printf(
			"lmsk=%d id=0x%X pos=(%d,%d) tiles=%ux%u px=%ux%u "
			"defaultOpaque=%u enabled=%u linked=%u ids=%zu lmor=%d(%d,%d)\n",
			LmskOk, LayerMask.LayerID, LayerMask.X, LayerMask.Y,
			LayerMask.Width, LayerMask.Height,
			LayerMask.Width * sai2::PixelTileSize,
			LayerMask.Height * sai2::PixelTileSize,
			unsigned(LayerMask.DefaultOpaque != 0),
			unsigned(LayerMask.Enabled != 0), unsigned(LayerMask.Linked != 0),
			LmskIdsOk ? LayerMaskIds.size() : 0, LmorOk, LayerMaskOrigin.X,
			LayerMaskOrigin.Y
		);

		sai2::LayerDescriptor SynthDesc{};
		SynthDesc.Type         = sai2::CanvasDataType::Layer;
		SynthDesc.LayerID      = 0x42u;
		SynthDesc.LinkGroupID  = 7u;
		SynthDesc.NameNumber   = sai2::LayerNameNumberParenthesized | 2u;
		SynthDesc.LayerTypeTag = sai::TagLE("fold");
		SynthDesc.OriginX      = -6;
		SynthDesc.OriginY      = 11;
		SynthDesc.X            = 1;
		SynthDesc.Y            = 2;
		SynthDesc.Width        = 10u;
		SynthDesc.Height       = 12u;
		SynthDesc.BlendingMode = sai::TagLE("pass");
		SynthDesc.Opacity      = 85u;
		SynthDesc.FolderDepth  = 2u;
		SynthDesc.LockFlags
			= sai2::LayerLockFlags::PreserveOpacity
			  | sai2::LayerLockFlags::ProtectMoving;
		SynthDesc.VisibilityFlags
			= sai2::LayerVisibilityFlags::Visible
			  | sai2::LayerVisibilityFlags::VisibilityMark;
		SynthDesc.StateFlags
			= sai2::LayerStateFlags::ClippingGroup
			  | sai2::LayerStateFlags::FolderOpen
			  | sai2::LayerStateFlags::Selected;

		std::array<std::byte, sizeof(sai2::LayerDescriptor)> DescBytes{};
		std::memcpy(DescBytes.data(), &SynthDesc, sizeof(SynthDesc));

		sai2::LayerDescriptor ParsedDesc{};
		const bool            DescOk
			= sai2::ParseLayerDescriptor(DescBytes, ParsedDesc);
		const std::u16string NamePlain
			= sai2::FormatLayerDisplayName(u"Layer", 0u);
		const std::u16string NameSeq
			= sai2::FormatLayerDisplayName(u"Layer", 3u);
		const std::u16string NameParen
			= sai2::FormatLayerDisplayName(u"Layer", ParsedDesc.NameNumber);
		std::printf(
			"layrDesc=%d id=0x%X type=%s link=%u depth=%u origin=(%d,%d) "
			"lock=0x%02X vis=0x%02X state=0x%02X names=\"%s\",\"%s\",\"%s\"\n",
			DescOk, ParsedDesc.LayerID,
			sai2::LayerTypeName(
				sai2::LayerTypeFromTag(ParsedDesc.LayerTypeTag)
			),
			ParsedDesc.LinkGroupID, unsigned(ParsedDesc.FolderDepth),
			ParsedDesc.OriginX, ParsedDesc.OriginY,
			unsigned(ParsedDesc.LockFlags),
			unsigned(ParsedDesc.VisibilityFlags),
			unsigned(ParsedDesc.StateFlags), Utf16ToUtf8(NamePlain).c_str(),
			Utf16ToUtf8(NameSeq).c_str(), Utf16ToUtf8(NameParen).c_str()
		);
		return EXIT_SUCCESS;
	}

	std::vector<std::string_view> Args;
	for( std::size_t i = 1; i < std::size_t(argc); ++i )
	{
		Args.emplace_back(argv[i]);
	}

	if( Args.empty() )
	{
		std::puts("sai2 file path required.");
		return EXIT_FAILURE;
	}

	const std::filesystem::path FilePath(Args[0]);
	if( !(std::filesystem::exists(FilePath)
		  && std::filesystem::is_regular_file(FilePath)) )
	{
		std::printf("Invalid path %s\n", FilePath.string().c_str());
		return EXIT_FAILURE;
	}

	const std::uintmax_t FileSize = std::filesystem::file_size(FilePath);

	std::ifstream          File(FilePath, std::ios::binary);
	std::vector<std::byte> FileData(FileSize);
	if( !File.is_open() )
	{
		std::printf("Error reading file contents %s\n", FilePath.string().c_str());
		return EXIT_FAILURE;
	}
	File.read(reinterpret_cast<char*>(FileData.data()), FileSize);
	File.close();

	std::map<std::uint32_t, LayerInfo> Layers;
	std::map<std::uint32_t, std::uint32_t> MaskHeights;
	std::map<std::uint32_t, std::uint32_t> MaskWidths;
	// Floating pixel node id -> region height (from lflo/mflo records)
	std::map<std::uint32_t, std::uint32_t> FloatingHeights;
	std::map<std::uint32_t, std::uint32_t> FloatingWidths;

	std::printf("== canvas entries ==\n");
	sai2::IterateCanvasData(
		FileData,
		[&Layers, &MaskHeights, &MaskWidths, &FloatingHeights,
		 &FloatingWidths](
			const sai2::CanvasHeader& Header, const sai2::CanvasEntry& Entry,
			std::span<const std::byte> Bytes
		) {
			(void)Header;
			std::printf(
				"%.4s id=%08X offset=%zu size~%zu\n",
				reinterpret_cast<const char*>(&Entry.Type), Entry.LayerID,
				std::size_t(Entry.BlobsOffset), Bytes.size_bytes()
			);

			if( Entry.Type == sai2::CanvasDataType::Mask )
			{
				sai2::MaskBlob Mask{};
				if( sai2::ParseMaskBlob(Bytes, Mask) )
				{
					MaskWidths[Entry.LayerID]  = Mask.Header.Width;
					MaskHeights[Entry.LayerID] = Mask.Header.Height;
					std::printf(
						"  mask version=%u pos=(%d,%d) tiles size=%ux%u "
						"(%ux%u px) records=%zu tail=0x%X\n",
						Mask.Header.Version, Mask.Header.X, Mask.Header.Y,
						Mask.Header.Width, Mask.Header.Height,
						Mask.Header.Width * sai2::PixelTileSize,
						Mask.Header.Height * sai2::PixelTileSize,
						Mask.Records.size(), Mask.Tail
					);
					if( Mask.HasOrigin )
					{
						std::printf(
							"    morg origin=(%d,%d)\n", Mask.Origin.X,
							Mask.Origin.Y
						);
					}
					for( const sai2::MaskRecord& Record : Mask.Records )
					{
						std::printf(
							"    record %.4s size=%u data=%zu bytes\n",
							reinterpret_cast<const char*>(&Record.Tag),
							Record.Size, Record.Data.size_bytes()
						);
					}
				}
				else
				{
					std::printf("  mask: parse failed\n");
				}
				return true;
			}

			if( Entry.Type != sai2::CanvasDataType::Layer )
			{
				return true;
			}

			sai2::LayerDescriptor      Descriptor{};
			std::span<const std::byte> RecordData;
			if( !sai2::ParseLayerDescriptor(Bytes, Descriptor, &RecordData) )
			{
				std::printf("  layr: parse failed\n");
				return true;
			}

			LayerInfo& Info = Layers[Descriptor.LayerID];
			Info.Width      = Descriptor.Width;
			Info.Height     = Descriptor.Height;

			const sai2::LayerType LayerType
				= sai2::LayerTypeFromTag(Descriptor.LayerTypeTag);
			std::printf(
				"  layr type=%.4s(%s) pos=(%d,%d) size=%ux%u "
				"blend=%.4s opacity=%u depth=%u link=%u origin=(%d,%d) "
				"vis=%u mark=%u clip=%u open=%u sel=%u lock=0x%02X\n",
				reinterpret_cast<const char*>(&Descriptor.LayerTypeTag),
				sai2::LayerTypeName(LayerType), Descriptor.X, Descriptor.Y,
				Descriptor.Width, Descriptor.Height,
				reinterpret_cast<const char*>(&Descriptor.BlendingMode),
				Descriptor.Opacity, unsigned(Descriptor.FolderDepth),
				Descriptor.LinkGroupID, Descriptor.OriginX, Descriptor.OriginY,
				unsigned(
					(Descriptor.VisibilityFlags
					 & sai2::LayerVisibilityFlags::Visible)
					!= 0
				),
				unsigned(
					(Descriptor.VisibilityFlags
					 & sai2::LayerVisibilityFlags::VisibilityMark)
					!= 0
				),
				unsigned(
					(Descriptor.StateFlags
					 & sai2::LayerStateFlags::ClippingGroup)
					!= 0
				),
				unsigned(
					(Descriptor.StateFlags & sai2::LayerStateFlags::FolderOpen)
					!= 0
				),
				unsigned(
					(Descriptor.StateFlags & sai2::LayerStateFlags::Selected)
					!= 0
				),
				unsigned(Descriptor.LockFlags)
			);

			std::vector<sai2::LayerRecord> Records;
			if( sai2::ParseLayerRecords(RecordData, Records) )
			{
				for( const sai2::LayerRecord& Record : Records )
				{
					std::printf(
						"    record %.4s size=%zu\n",
						reinterpret_cast<const char*>(&Record.Tag),
						Record.Data.size_bytes()
					);

					if( Record.Tag == sai::TagLE("name") )
					{
						std::u16string Name;
						if( sai2::ParseLayerName(Record.Data, Name) )
						{
							const std::u16string FullName
								= sai2::FormatLayerDisplayName(
									Name, Descriptor.NameNumber
								);
							if( Descriptor.NameNumber != 0 )
							{
								std::printf(
									"      name=\"%s\" (base=\"%s\", num=0x%X)\n",
									Utf16ToUtf8(FullName).c_str(),
									Utf16ToUtf8(Name).c_str(),
									Descriptor.NameNumber
								);
							}
							else
							{
								std::printf(
									"      name=\"%s\"\n",
									Utf16ToUtf8(FullName).c_str()
								);
							}
						}
					}
					else if( Record.Tag == sai::TagLE("lmsk") )
					{
						sai2::LayerMask Mask{};
						if( sai2::ParseLayerMask(Record.Data, Mask) )
						{
							Info.MaskIds.push_back(Mask.LayerID);
							MaskWidths[Mask.LayerID]  = Mask.Width;
							MaskHeights[Mask.LayerID] = Mask.Height;
							std::printf(
								"      lmsk id=0x%08X (parent 0x%08X) "
								"pos=(%d,%d) tiles=%ux%u (%ux%u px) "
								"defaultOpaque=%u enabled=%u linked=%u\n",
								Mask.LayerID, Descriptor.LayerID, Mask.X,
								Mask.Y, Mask.Width, Mask.Height,
								Mask.Width * sai2::PixelTileSize,
								Mask.Height * sai2::PixelTileSize,
								unsigned(Mask.DefaultOpaque != 0),
								unsigned(Mask.Enabled != 0),
								unsigned(Mask.Linked != 0)
							);
						}
					}
					else if( Record.Tag == sai::TagLE("lmor") )
					{
						sai2::MaskOrigin Origin{};
						if( sai2::ParseLayerMaskOrigin(Record.Data, Origin) )
						{
							std::printf(
								"      lmor origin=(%d,%d)\n", Origin.X,
								Origin.Y
							);
						}
					}
					else if(
						Record.Tag == sai::TagLE("lflo")
						|| Record.Tag == sai::TagLE("mflo")
					)
					{
						sai2::FloatingRegion Region{};
						if( sai2::ParseFloatingRegion(Record.Data, Region) )
						{
							FloatingHeights[Region.LayerID] = Region.Height;
							FloatingWidths[Region.LayerID]  = Region.Width;
							std::printf(
								"      floating id=0x%08X pos=(%d,%d) "
								"size=%ux%u\n",
								Region.LayerID, Region.X, Region.Y,
								Region.Width, Region.Height
							);
						}
					}
					else if(
						Record.Tag == sai::TagLE("lfor")
						|| Record.Tag == sai::TagLE("mfor")
					)
					{
						sai2::FloatingOrigin Origin{};
						if( sai2::ParseFloatingOrigin(Record.Data, Origin) )
						{
							std::printf(
								"      floating origin=(%d,%d)\n", Origin.X,
								Origin.Y
							);
						}
					}
					else if( Record.Tag == sai::TagLE("frng") )
					{
						sai2::FringeEffect Effect{};
						if( sai2::ParseFringeRecord(Record.Data, Effect) )
						{
							std::printf(
								"      effect=fringe mode=%.4s width=%u "
								"strength=%u\n",
								reinterpret_cast<const char*>(&Effect.Mode),
								Effect.Width, Effect.Strength
							);
						}
					}
					else if( Record.Tag == sai::TagLE("ceff") )
					{
						sai2::ColBinEffect Effect{};
						if( sai2::ParseColBinRecord(Record.Data, Effect) )
						{
							std::printf(
								"      effect=colbin mode=%.4s strength=%u\n",
								reinterpret_cast<const char*>(&Effect.Mode),
								Effect.Strength
							);
						}
					}
					else if( Record.Tag == sai::TagLE("bton") )
					{
						sai2::BintoneEffect Effect{};
						if( sai2::ParseBintoneRecord(Record.Data, Effect) )
						{
							const sai2::BintoneShape Shape
								= sai2::BintoneShapeFromTag(Effect.ShapeTag);
							std::printf(
								"      effect=bintone shape=%s lpi=%u angle=%d\n",
								sai2::BintoneShapeName(Shape), Effect.Lpi,
								Effect.Angle
							);
						}
					}
					else if( Record.Tag == sai::TagLE("ptex") )
					{
						sai2::LayerTextureEffect Effect{};
						if( sai2::ParseLayerTextureRecord(Record.Data, Effect) )
						{
							std::printf(
								"      texture strength=%u scale=%u invert=%u "
								"path=\"%s\"\n",
								Effect.Strength, Effect.Scale,
								unsigned(Effect.Invert),
								Utf16ToUtf8(Effect.Path).c_str()
							);
						}
					}
				}
			}
			return true;
		}
	);

	std::printf("== pixel / mask blobs ==\n");
	sai2::IterateCanvasData(
		FileData,
		[&Layers, &MaskHeights, &MaskWidths, &FloatingHeights,
		 &FloatingWidths](
			const sai2::CanvasHeader& Header, const sai2::CanvasEntry& Entry,
			std::span<const std::byte> Bytes
		) {
			(void)Header;

			if( Entry.Type != sai2::CanvasDataType::LayerPixels
				&& Entry.Type != sai2::CanvasDataType::FPixels
				&& Entry.Type != sai2::CanvasDataType::MaskPixels )
			{
				return true;
			}

			std::uint32_t Height = 0;
			auto          It     = Layers.find(Entry.LayerID);
			if( It != Layers.end() )
			{
				Height = It->second.Height;
			}
			if( Height == 0 )
			{
				auto MaskIt = MaskHeights.find(Entry.LayerID);
				if( MaskIt != MaskHeights.end() )
				{
					Height = MaskIt->second;
				}
			}
			if( Height == 0 )
			{
				auto FloatingIt = FloatingHeights.find(Entry.LayerID);
				if( FloatingIt != FloatingHeights.end() )
				{
					Height = FloatingIt->second;
				}
			}

			std::uint32_t TileWidth = 0;
			if( It != Layers.end() )
			{
				TileWidth = It->second.Width;
			}
			if( TileWidth == 0 )
			{
				auto MaskWidthIt = MaskWidths.find(Entry.LayerID);
				if( MaskWidthIt != MaskWidths.end() )
				{
					TileWidth = MaskWidthIt->second;
				}
			}
			if( TileWidth == 0 )
			{
				auto FloatingWidthIt = FloatingWidths.find(Entry.LayerID);
				if( FloatingWidthIt != FloatingWidths.end() )
				{
					TileWidth = FloatingWidthIt->second;
				}
			}

			bool Guessed = false;
			if( Height == 0 )
			{
				Guessed = sai2::GuessPixelBlobHeight(Bytes, Height);
				if( !Guessed )
				{
					std::printf(
						"%.4s id=%08X: cannot determine row count\n",
						reinterpret_cast<const char*>(&Entry.Type), Entry.LayerID
					);
					return true;
				}
			}

			sai2::PixelBlob Pixel{};
			if( !sai2::ParsePixelBlob(Bytes, Height, Pixel) )
			{
				std::printf(
					"%.4s id=%08X: pixel parse failed\n",
					reinterpret_cast<const char*>(&Entry.Type), Entry.LayerID
				);
				return true;
			}

			std::size_t Offset = 0;
			std::size_t SkipSegments = 0;
			std::size_t ColorSegments = 0;
			std::size_t DataSegments = 0;
			std::size_t BadRows = 0;
			std::size_t DecodedPixels = 0;
			std::size_t NonZeroPixels = 0;
			std::uint32_t FirstPixel = 0;

			// Mask pixels are single-channel 16bpc (2-byte color), layer
			// pixels are RGBA 16bpc (8-byte color)
			const std::uint8_t ColorBytes
				= MaskHeights.count(Entry.LayerID) ? 2 : 8;

			for( std::uint32_t Row = 0; Row < Height; ++Row )
			{
				const std::uint32_t RowSize = Pixel.RowSizes[Row];
				if( Offset + RowSize > Pixel.Rows.size_bytes() )
				{
					++BadRows;
					break;
				}

				std::span<const std::byte> RowData
					= Pixel.Rows.subspan(Offset, RowSize);
				Offset += RowSize;

				std::vector<sai2::PixelRowSegment> Segments;
				if( !sai2::ParsePixelRowSegments(RowData, Segments, ColorBytes) )
				{
					++BadRows;
					continue;
				}

				for( const sai2::PixelRowSegment& Segment : Segments )
				{
					switch( Segment.Type )
					{
					case sai2::PixelSegmentType::Skip:
						++SkipSegments;
						break;
					case sai2::PixelSegmentType::Color:
						++ColorSegments;
						break;
					case sai2::PixelSegmentType::End:
						break;
					case sai2::PixelSegmentType::Data:
					{
						++DataSegments;
						if( DataSegments != 1 )
						{
							break;
						}

						const std::vector<std::byte> Decoded
							= sai2::DecodePixelSegment(
								Segment.Payload, 1024, 4
							);
						if( Decoded.empty() )
						{
							break;
						}

						DecodedPixels = Decoded.size() / 4;
						const std::uint32_t* Pixels
							= reinterpret_cast<const std::uint32_t*>(
								Decoded.data()
							);
						FirstPixel = Pixels[0];
						for( std::size_t i = 0; i < DecodedPixels; ++i )
						{
							NonZeroPixels += (Pixels[i] != 0);
						}
						break;
					}
					}
				}
			}

			std::printf(
				"%.4s id=%08X: type=%s rows=%u%s segs(skip/color/data)=%zu/%zu/"
				"%zu bad=%zu",
				reinterpret_cast<const char*>(&Entry.Type), Entry.LayerID,
				BlobTypeName(Pixel.Type), Height,
				Guessed ? " (guessed)" : "", SkipSegments, ColorSegments,
				DataSegments, BadRows
			);

			if( DecodedPixels != 0 )
			{
				std::printf(
					" first-strip: pixels=%zu nonzero=%zu first=%08X",
					DecodedPixels, NonZeroPixels, FirstPixel
				);
			}

			const std::uint8_t Channels
				= sai2::DetectPixelBlobChannels(Bytes);
			std::printf(" channels=%u", Channels);

			if( Height != 0 )
			{
				std::vector<std::byte> Image;
				if( sai2::DecodePixelBlobToBGRA(
						Bytes, TileWidth, Height, Image, Channels
					) )
				{
					std::size_t NonZeroAlpha = 0;
					for( std::size_t i = 3; i < Image.size(); i += 4 )
					{
						if( Image[i] != std::byte{0} )
						{
							++NonZeroAlpha;
						}
					}
					std::printf(
						" image=%ux%u nonzero-alpha=%zu",
						TileWidth * sai2::PixelTileSize,
						Height * sai2::PixelTileSize, NonZeroAlpha
					);
				}
				else
				{
					std::printf(" image=decode-failed");
				}
			}
			std::printf("\n");

			return true;
		}
	);

	return EXIT_SUCCESS;
}





