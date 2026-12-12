#include <algorithm>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>

#include <filesystem>
#include <fstream>
#include <span>
#include <string_view>
#include <vector>

#include <sai2.hpp>

#include "stb_image.h"
#include "stb_image_write.h"

// Read a type from a span of bytes, and offset the span
// forward by the size of the type
template<typename T>
const T& ReadType(std::span<const std::byte>& Bytes)
{
	assert(Bytes.size_bytes() >= sizeof(T));
	const T& Result = *reinterpret_cast<const T*>(Bytes.data());
	Bytes           = Bytes.subspan(sizeof(T));
	return Result;
}

using ThumbnailT
	= std::tuple<std::unique_ptr<std::byte[]>, std::uint32_t, std::uint32_t>;

bool IterateCanvasItem(
	const std::filesystem::path& FilePath,
	const std::filesystem::path& DestPath,
	const sai2::CanvasHeader& Header,
	const sai2::CanvasEntry& TableEntry, std::span<const std::byte> Bytes,
	bool& OutSuccess
)
{
	(void)FilePath;
	std::printf(
		"%.4s:%08X @ %016llX\n", reinterpret_cast<const char*>(&TableEntry.Type),
		TableEntry.LayerID,
		static_cast<unsigned long long>(TableEntry.BlobsOffset)
	);

	switch( TableEntry.Type )
	{
	case sai2::CanvasDataType::ThumbnailLossy:
	{
		if( const auto JpegStream = sai2::ExtractJssfToJpeg(Bytes);
			!std::get<0>(JpegStream).empty() )
		{
			// Decode jpeg stream
			const auto& JpegData = std::get<0>(JpegStream);

			// Decode jpeg data into RGBA8
			int      JpegWidth       = 0;
			int      JpegHeight      = 0;
			int      JpegChannels    = 0;
			stbi_uc* JpegDecodedData = stbi_load_from_memory(
				reinterpret_cast<const stbi_uc*>(JpegData.data()),
				static_cast<int>(JpegData.size()), &JpegWidth, &JpegHeight,
				&JpegChannels, 4
			);
			if( JpegDecodedData == nullptr )
			{
				std::printf(
					"Failed to decode JSSF JPEG stream: %s\n",
					stbi_failure_reason()
				);
				return false;
			}

			// Write decoded pixel data into a png
			OutSuccess = stbi_write_png(
				DestPath.string().c_str(), JpegWidth, JpegHeight, 4,
				JpegDecodedData, 0
			) != 0;

			stbi_image_free(JpegDecodedData);
		}
		else
		{
			std::puts("Failed to extract JSSF thumbnail.");
		}
		// Quit at the first thumbnail
		return false;
	}
	case sai2::CanvasDataType::ThumbnailLossless:
	{
		if( auto Extracted = sai2::ExtractDpcmToBGRA(Header, Bytes);
			!std::get<0>(Extracted).empty() )
		{
			std::vector<std::byte>& ThumbnailData = std::get<0>(Extracted);

			const std::span<std::uint32_t> ThumbnailImage(
				reinterpret_cast<std::uint32_t*>(ThumbnailData.data()),
				std::get<1>(Extracted) * std::get<2>(Extracted)
			);

			//// BGRA to RGBA
			for( std::uint32_t& Pixel : ThumbnailImage )
			{
				// G and R are already where they need to be.
				// Just swap B and R channels
				const std::uint8_t R = ((Pixel >> 16));
				const std::uint8_t B = ((Pixel >> 0));
				Pixel = (Pixel & 0xFF'00'FF'00) | R | (std::uint32_t(B) << 16);
			}

			OutSuccess = stbi_write_png(
				DestPath.string().c_str(), std::get<1>(Extracted),
				std::get<2>(Extracted), 4, ThumbnailImage.data(), 0
			) != 0;
		}
		else
		{
			std::puts("Failed to extract DPCM thumbnail.");
		}
		// Quit at the first thumbnail
		return false;
	}
	default:
	{
		break;
	}
	}

	return true;
};

int main(int argc, char* argv[])
{
	std::vector<std::string_view> Args;

	for( std::size_t i = 1; i < std::size_t(argc); ++i )
	{
		Args.emplace_back(argv[i]);
	}

	if(Args.size() < 2)
	{
		std::puts("Input and output paths required.");
		return EXIT_FAILURE;
	}

	const std::filesystem::path FilePath(Args[0]);
	const std::filesystem::path DestPath(Args[1]);
	if( !(std::filesystem::exists(FilePath)
			&& std::filesystem::is_regular_file(FilePath)) )
	{
		// Not a file
		std::printf("Invalid path %s\n", FilePath.string().c_str());
		return EXIT_FAILURE;
	}
	const std::uintmax_t FileSize = std::filesystem::file_size(FilePath);

	std::ifstream          File(FilePath, std::ios::binary);
	std::vector<std::byte> FileData(FileSize);

	if( File.is_open() )
	{
		File.read(
			reinterpret_cast<char*>(FileData.data()),
			static_cast<std::streamsize>(FileSize)
		);
		const std::streamsize BytesRead = File.gcount();
		File.close();

		if( BytesRead < 0
			|| static_cast<std::uintmax_t>(BytesRead) != FileSize )
		{
			std::printf(
				"Incomplete read of %s (%lld/%llu bytes)\n",
				FilePath.string().c_str(), static_cast<long long>(BytesRead),
				static_cast<unsigned long long>(FileSize)
			);
			return EXIT_FAILURE;
		}

		bool Extracted = false;
		const auto CanvasDataProc = [&FilePath, &DestPath, &Extracted](
										const sai2::CanvasHeader& Header,
										const sai2::CanvasEntry& TableEntry,
										std::span<const std::byte> Bytes
									) {
			return IterateCanvasItem(
				FilePath, DestPath, Header, TableEntry, Bytes, Extracted
			);
		};

		if( !sai2::IterateCanvasData(FileData, CanvasDataProc) || !Extracted )
		{
			return EXIT_FAILURE;
		}
	}
	else
	{
		std::printf("Error reading file contents %s\n", FilePath.string().c_str());
		return EXIT_FAILURE;
	}

	return EXIT_SUCCESS;
}