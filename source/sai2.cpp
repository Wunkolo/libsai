#include <sai2.hpp>

#include <algorithm>
#include <cassert>
#include <cstring>
#include <limits>

namespace
{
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

// Internal utility-type for handling 16bpc RGBA pixels
union Pixel16Bpc
{
	std::array<std::int16_t, 4>  i16;
	std::array<std::uint16_t, 4> u16;
	std::uint64_t                u64;

	// Saturated 16bpc->8bpc
	std::uint32_t To8BpcSaturated() const
	{
		std::uint32_t Result = 0u;
		for( std::uint8_t CurChannel = 0u; CurChannel < 4u; ++CurChannel )
		{
			const std::uint8_t ChannelValue = std::uint8_t(
				u16[CurChannel] > 0xFFu ? 0xFFu : u16[CurChannel]
			);

			Result |= (std::uint32_t(ChannelValue) << (CurChannel * 8u));
		}
		return Result;
	}

	static Pixel16Bpc From8Bpc(std::uint32_t Pixel)
	{
		Pixel16Bpc Result;
		for( std::uint8_t CurChannel = 0u; CurChannel < 4u; ++CurChannel )
		{
			Result.u16[CurChannel] = ((Pixel >> (8u * CurChannel)) & 0xFFu);
		}
		return Result;
	}
};
static_assert(sizeof(Pixel16Bpc) == sizeof(std::uint64_t));

inline Pixel16Bpc Add16Bpc(const Pixel16Bpc A, const Pixel16Bpc B)
{
	Pixel16Bpc Result;
	std::transform(
		A.u16.begin(), A.u16.end(), B.u16.begin(), Result.u16.begin(),
		std::plus<std::uint16_t>()
	);
	return Result;
}

template<typename T>
	requires std::integral<T>
T AddSaturated(T A, T B)
{
	if constexpr( std::is_signed<T>::value )
	{
		if( A > 0 && B > std::numeric_limits<T>::max() - A )
		{
			return std::numeric_limits<T>::max();
		}
		else if( A < 0 && B < std::numeric_limits<T>::min() - A )
		{
			return std::numeric_limits<T>::min();
		}
	}
	else if( B > std::numeric_limits<T>::max() - A )
	{
		return std::numeric_limits<T>::max();
	}
	return A + B;
}

template<typename T>
	requires std::integral<T>
T SubSaturated(T A, T B)
{
	if( B > 0 && A < std::numeric_limits<T>::min() + B )
	{
		return std::numeric_limits<T>::min();
	}
	else if( B < 0 && A > std::numeric_limits<T>::max() + B )
	{
		return std::numeric_limits<T>::max();
	}
	else
	{
		return A - B;
	}
}

inline Pixel16Bpc AddSaturated16Bpc(const Pixel16Bpc A, const Pixel16Bpc B)
{
	Pixel16Bpc Result;
	std::transform(
		A.u16.begin(), A.u16.end(), B.u16.begin(), Result.u16.begin(),
		AddSaturated<std::uint16_t>
	);
	return Result;
}

inline Pixel16Bpc SubSaturated16Bpc(const Pixel16Bpc A, const Pixel16Bpc B)
{
	Pixel16Bpc Result;
	std::transform(
		A.u16.begin(), A.u16.end(), B.u16.begin(), Result.u16.begin(),
		SubSaturated<std::uint16_t>
	);
	return Result;
}

} // namespace

namespace sai2
{

bool IterateCanvasData(
	const std::span<const std::byte>     FileData,
	const std::function<CanvasDataProcT> CanvasDataProc
)
{
	std::span<const std::byte> Bytes  = FileData;
	const CanvasHeader&        Header = ReadType<CanvasHeader>(Bytes);

	if( std::strncmp(Header.Identifier.data(), "SAI-CANVAS-TYPE0", 16) != 0 )
	{
		// Not a sai2 file
		return false;
	}

	const std::span<const sai2::CanvasEntry> TableEntries(
		reinterpret_cast<const sai2::CanvasEntry*>(Bytes.data()),
		Header.TableCount
	);

	Bytes = Bytes.subspan(Header.TableCount * sizeof(sai2::CanvasEntry));

	for( std::size_t TableEntryIndex = 0; TableEntryIndex < Header.TableCount;
		 ++TableEntryIndex )
	{
		const sai2::CanvasEntry& TableEntry = TableEntries[TableEntryIndex];

		const std::size_t DataSize
			= ((TableEntryIndex + 1) == Header.TableCount)
				? std::dynamic_extent
				: (TableEntries[TableEntryIndex + 1].BlobsOffset
				   - TableEntry.BlobsOffset);

		if( !CanvasDataProc(
				Header, TableEntry,
				FileData.subspan(TableEntry.BlobsOffset, DataSize)
			) )
		{
			// Stop iterating if the user function returns false
			break;
		}
	}

	return true;
}

std::size_t UnpackDeltaRLE16(
	std::span<const std::byte> Compressed, std::span<std::int16_t> Decompressed,
	std::uint32_t PixelCount, std::uint8_t OutputChannels,
	std::uint8_t InputChannels
)
{
	const std::size_t CompressedSize = Compressed.size_bytes();

	std::uint32_t RemainingBits    = 0;
	std::uint64_t CurControlMask64 = 0;

	for( std::uint8_t CurrentChannel = 0; CurrentChannel < InputChannels;
		 ++CurrentChannel )
	{

		std::uint32_t CurChannelPixelCount = 0;

		auto CurPixelWrite = Decompressed;

		// Decode channel
		while( true )
		{
			// Shift in more bits
			while( (RemainingBits < 32) && (Compressed.size_bytes() > 0) )
			{
				const std::uint32_t ShiftAmount = RemainingBits;

				// This is an additional level of error-checking that sai does
				// not do. Sai reads 32-bit words all the time and will even
				// read invalid bytes if not aligned to 4-bytes. This has the
				// same effect as padding with zero-bytes.
				std::uint64_t NewWord = 0;
				if( Compressed.size_bytes() >= sizeof(std::uint32_t) )
				{
					NewWord = ReadType<std::uint32_t>(Compressed);
					RemainingBits += 32;
				}
				else if( Compressed.size_bytes() >= sizeof(std::uint16_t) )
				{
					NewWord = ReadType<std::uint16_t>(Compressed);
					RemainingBits += 16;
				}
				else if( Compressed.size_bytes() >= sizeof(std::uint8_t) )
				{
					NewWord = ReadType<std::uint8_t>(Compressed);
					RemainingBits += 8;
				}
				CurControlMask64 |= (NewWord << ShiftAmount);

				// CurControlMask64
				// 	|= (static_cast<std::uint64_t>(
				// 			ReadType<std::uint32_t>(Compressed)
				// 		)
				// 		<< ShiftAmount);
			}

			if( CurControlMask64 == 0u )
			{
				return 0;
			}

			// Find the first set bit, and the bit right after
			const std::uint8_t FirstSetBitIndex
				= std::countr_zero(CurControlMask64);
			const std::uint64_t NextSetBitMask
				= CurControlMask64 >> std::uint8_t(FirstSetBitIndex + 1);

			const std::uint32_t CurOpCode
				= (2 * FirstSetBitIndex) | (NextSetBitMask & 1);
			RemainingBits -= (2 + FirstSetBitIndex);

			// Too many zero bits?
			assert(CurOpCode <= 0xF);

			CurControlMask64 = NextSetBitMask >> 1;

			// Write a singular zero
			if( CurOpCode == 0u )
			{
				CurPixelWrite[CurrentChannel] = 0;

				// Next Pixel
				assert(CurPixelWrite.size() >= OutputChannels);
				++CurChannelPixelCount;
				CurPixelWrite = CurPixelWrite.subspan(OutputChannels);
			}
			// Write Value
			else if( CurOpCode <= 0xE )
			{
				// The opcode itself is the number of bits to consume

				// 000... or 111... if last bit is active
				const std::int32_t BitActiveMask
					= -((CurControlMask64 & (1 << CurOpCode)) != 0);

				// Mask of bits to read
				const std::uint64_t BitValueMask = ((1 << CurOpCode) - 1);
				const std::uint64_t BitValue
					= (CurControlMask64 & BitValueMask);

				const std::int16_t ChannelValue
					= (BitActiveMask & 1)
					+ (BitActiveMask ^ (((1 << CurOpCode) | BitValue) - 1));

				RemainingBits -= (CurOpCode + 1);
				CurControlMask64 >>= (CurOpCode + 1);

				// Write the actual pixel-value
				CurPixelWrite[CurrentChannel] = ChannelValue;

				// Next Pixel
				assert(CurPixelWrite.size() >= OutputChannels);
				++CurChannelPixelCount;
				CurPixelWrite = CurPixelWrite.subspan(OutputChannels);
			}
			// Fill pixel channels with zeroes
			else if( CurOpCode == 0xF )
			{
				// Next 7 bits are the pixel-count
				const std::uint64_t ZeroFillCount
					= (CurControlMask64 & 0x7F) + 8;
				RemainingBits -= 7;
				CurControlMask64 >>= 7;

				// Write channel values
				for( std::size_t i = 0; i < ZeroFillCount; ++i )
				{
					CurPixelWrite[(i * OutputChannels) + CurrentChannel] = 0;
				}

				// Next Pixel
				assert(
					CurPixelWrite.size() >= (OutputChannels * ZeroFillCount)
				);
				CurChannelPixelCount += ZeroFillCount;
				CurPixelWrite
					= CurPixelWrite.subspan(OutputChannels * ZeroFillCount);
			}
			else
			{
				// Invalid opcode
				return 0;
			}

			if( CurChannelPixelCount >= PixelCount )
			{
				// Move onto next channel
				break;
			}
		}
	}

	// Pad unused channels with zero
	if( InputChannels < OutputChannels )
	{
		for( std::size_t CurChannel = InputChannels;
			 CurChannel < OutputChannels; ++CurChannel )
		{
			auto CurChannelWrite = Decompressed.subspan(CurChannel);

			for( std::size_t i = 0; i < PixelCount; ++i )
			{
				CurChannelWrite[i * OutputChannels] = 0;
			}
		}
	}

	// Return number of bytes read, including any unprocessed bits

	// Total number of bytes consumed
	const std::size_t TotalReadBytes = CompressedSize - Compressed.size_bytes();

	// If there are any left-over bits that haven't been read, then the next
	// stream will need them
	const std::size_t RemainingBytes = RemainingBits / 8;
	return TotalReadBytes - RemainingBytes;
}

uint32_t DeltaUnpackRow16Bpc(
	uint32_t* Dest8Bpc, const std::uint32_t* PreviousRow8Bpc,
	const std::uint64_t* DeltaEncoded16Bpc, const std::uint32_t PixelCount
)
{
	uint32_t result = 65280ULL;

	// 0x0000, 0x0000, 0x0000, 0x0000, 0xff00, 0xff00, 0xff00, 0xff00
	Pixel16Bpc PixelFF00;
	PixelFF00.u16.fill(0xFF00u);

	Pixel16Bpc PreviousRowPixel16Bpc = {};
	Pixel16Bpc Sum16Bpc              = {};
	for( std::size_t i = 0; i < PixelCount; ++i )
	{
		// 8->16bpc
		const Pixel16Bpc CurPreviousRowPixel16Bpc
			= Pixel16Bpc::From8Bpc(*PreviousRow8Bpc);

		const Pixel16Bpc& CurrentPixelDelta
			= *reinterpret_cast<const Pixel16Bpc*>(DeltaEncoded16Bpc);

		Sum16Bpc = Add16Bpc(
			SubSaturated16Bpc(
				AddSaturated16Bpc(
					SubSaturated16Bpc(
						Add16Bpc(Sum16Bpc, CurPreviousRowPixel16Bpc),
						PreviousRowPixel16Bpc
					),
					PixelFF00
				),
				PixelFF00
			),
			CurrentPixelDelta
		);

		// Saturate 16u->8u
		*Dest8Bpc = Sum16Bpc.To8BpcSaturated();

		++DeltaEncoded16Bpc;
		++PreviousRow8Bpc;
		++Dest8Bpc;

		PreviousRowPixel16Bpc = CurPreviousRowPixel16Bpc;
	}
	return result;
}

// uint32_t DeltaUnpackRow16BpcSSE(
// 	uint32_t* Dest8Bpc, const std::uint32_t* PreviousRow8Bpc,
// 	const std::uint64_t* DeltaEncoded16Bpc, const std::uint32_t PixelCount
// )
// {
// 	uint32_t result = 65280ULL;

// 	// 0x0000, 0x0000, 0x0000, 0x0000, 0xff00, 0xff00, 0xff00, 0xff00
// 	const __m128i VecFF00 = _mm_shufflelo_epi16(_mm_cvtsi32_si128(0xFF00u), 0);

// 	__m128i PreviousRowPixel16Bpc = _mm_setzero_si128();
// 	__m128i Sum16Bpc              = _mm_setzero_si128();
// 	for( std::size_t i = 0; i < PixelCount; ++i )
// 	{
// 		// 8->16bpc
// 		const __m128i CurPreviousRowPixel16Bpc = _mm_unpacklo_epi8(
// 			_mm_cvtsi32_si128(*PreviousRow8Bpc), _mm_setzero_si128()
// 		);
// 		const __m128i CurrentDelta = _mm_loadl_epi64(
// 			reinterpret_cast<const __m128i*>(DeltaEncoded16Bpc)
// 		);

// 		Sum16Bpc = _mm_add_epi16(
// 			_mm_subs_epu16(
// 				_mm_adds_epu16(
// 					_mm_subs_epu16(
// 						_mm_add_epi16(Sum16Bpc, CurPreviousRowPixel16Bpc),
// 						PreviousRowPixel16Bpc
// 					),
// 					VecFF00
// 				),
// 				VecFF00
// 			),
// 			CurrentDelta
// 		);
// 		const __m128i CurPixel16bpc = _mm_move_epi64(Sum16Bpc);

// 		// Saturate 16u->8u
// 		*Dest8Bpc
// 			= _mm_cvtsi128_si32(_mm_packus_epi16(CurPixel16bpc, CurPixel16bpc));

// 		++DeltaEncoded16Bpc;
// 		++PreviousRow8Bpc;
// 		++Dest8Bpc;
// 		PreviousRowPixel16Bpc = _mm_move_epi64(CurPreviousRowPixel16Bpc);
// 	}
// 	return result;
// }

// Extracts JSSF thumbnail data into a more-standard JPEG stream
// JSSF is practically a more concisely packed stream of MCU tiles that can be
// converted into a more standard JPEG.
std::vector<std::byte> ConvertJssfToJpeg(
	std::span<const std::byte> JssfBytes, std::uint16_t JssfWidth,
	std::uint16_t JssfHeight, std::uint16_t JssfChannels
)
{

	// Extract the JPEG data into a standard JPEG stream while decoding
	std::vector<std::byte> JpegData;
	const auto PushJpegBytes = [&](std::span<const std::byte> Data) -> void {
		JpegData.insert(JpegData.end(), Data.begin(), Data.end()); // Data
	};
	const auto PushJpegData8 = [&](const std::uint8_t& Data) -> void {
		JpegData.push_back(std::bit_cast<std::byte>(Data));
	};
	const auto PushJpegData16 = [&](const std::uint16_t& Data) -> void {
		PushJpegData8(std::uint8_t(Data >> 8)); // Hi
		PushJpegData8(std::uint8_t(Data));      // Lo
	};

	// SOI - Start of image
	PushJpegData16(0xFF'D8);

	/// Quantization Tables
	const std::span<const std::byte, 64> JssfLumaQuant = JssfBytes.first<64>();
	JssfBytes                                          = JssfBytes.subspan(64);

	// Preemptively read the next quant table, but don't move the stream forward
	// if we're not an actually colored image
	const std::span<const std::byte, 64> JssChromaQuant = JssfBytes.first<64>();
	if( JssfChannels > 1 )
	{
		JssfBytes = JssfBytes.subspan(64);
	}

	// DQT - Define quantization table
	PushJpegData16(0xFF'DB);
	// Length
	// If there is more than 1 channel, then we must store both tables
	PushJpegData16((JssfChannels > 1 ? 65 : 0) + 67);

	// Luma Quantization Table
	PushJpegData8(0x0'0); // 4:Precision 4:Table Id
	JpegData.insert(JpegData.end(), JssfLumaQuant.begin(), JssfLumaQuant.end());

	// Chroma Quantization Table
	if( JssfChannels > 1 )
	{
		PushJpegData8(0x0'1); // 4:Precision 4:Table Id
		JpegData.insert(
			JpegData.end(), JssChromaQuant.begin(), JssChromaQuant.end()
		);
	}

	/// Huffman tables
	// Default huffman tables
	static const std::uint8_t HuffmanLut0[29] = {
		// DC/AC : Id
		0x0'0,
		// 16 code length counters
		0x00, 0x01, 0x05, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x00, 0x00, 0x00,
		0x00, 0x00, 0x00, 0x00,
		// Huffman codes
		0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0A, 0x0B
	};
	static const std::uint8_t HuffmanLut1[179] = {
		// DC/AC : Id
		0x1'0,
		// 16 code length counters
		0x00, 0x02, 0x01, 0x03, 0x03, 0x02, 0x04, 0x03, 0x05, 0x05, 0x04, 0x04,
		0x00, 0x00, 0x01, 0x7D,
		// Huffman codes
		0x01, 0x02, 0x03, 0x00, 0x04, 0x11, 0x05, 0x12, 0x21, 0x31, 0x41, 0x06,
		0x13, 0x51, 0x61, 0x07, 0x22, 0x71, 0x14, 0x32, 0x81, 0x91, 0xA1, 0x08,
		0x23, 0x42, 0xB1, 0xC1, 0x15, 0x52, 0xD1, 0xF0, 0x24, 0x33, 0x62, 0x72,
		0x82, 0x09, 0x0A, 0x16, 0x17, 0x18, 0x19, 0x1A, 0x25, 0x26, 0x27, 0x28,
		0x29, 0x2A, 0x34, 0x35, 0x36, 0x37, 0x38, 0x39, 0x3A, 0x43, 0x44, 0x45,
		0x46, 0x47, 0x48, 0x49, 0x4A, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58, 0x59,
		0x5A, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68, 0x69, 0x6A, 0x73, 0x74, 0x75,
		0x76, 0x77, 0x78, 0x79, 0x7A, 0x83, 0x84, 0x85, 0x86, 0x87, 0x88, 0x89,
		0x8A, 0x92, 0x93, 0x94, 0x95, 0x96, 0x97, 0x98, 0x99, 0x9A, 0xA2, 0xA3,
		0xA4, 0xA5, 0xA6, 0xA7, 0xA8, 0xA9, 0xAA, 0xB2, 0xB3, 0xB4, 0xB5, 0xB6,
		0xB7, 0xB8, 0xB9, 0xBA, 0xC2, 0xC3, 0xC4, 0xC5, 0xC6, 0xC7, 0xC8, 0xC9,
		0xCA, 0xD2, 0xD3, 0xD4, 0xD5, 0xD6, 0xD7, 0xD8, 0xD9, 0xDA, 0xE1, 0xE2,
		0xE3, 0xE4, 0xE5, 0xE6, 0xE7, 0xE8, 0xE9, 0xEA, 0xF1, 0xF2, 0xF3, 0xF4,
		0xF5, 0xF6, 0xF7, 0xF8, 0xF9, 0xFA
	};

	static const std::uint8_t HuffmanLut2[29] = {
		// DC/AC : Id
		0x0'1,
		// 16 code length counters
		0x00, 0x03, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x00,
		0x00, 0x00, 0x00, 0x00,
		// Huffman codes
		0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0A, 0x0B
	};

	static const std::uint8_t HuffmanLut3[179] = {
		// DC/AC : Id
		0x1'1,
		// 16 code length counters
		0x00, 0x02, 0x01, 0x02, 0x04, 0x04, 0x03, 0x04, 0x07, 0x05, 0x04, 0x04,
		0x00, 0x01, 0x02, 0x77,
		// Huffman codes
		0x00, 0x01, 0x02, 0x03, 0x11, 0x04, 0x05, 0x21, 0x31, 0x06, 0x12, 0x41,
		0x51, 0x07, 0x61, 0x71, 0x13, 0x22, 0x32, 0x81, 0x08, 0x14, 0x42, 0x91,
		0xA1, 0xB1, 0xC1, 0x09, 0x23, 0x33, 0x52, 0xF0, 0x15, 0x62, 0x72, 0xD1,
		0x0A, 0x16, 0x24, 0x34, 0xE1, 0x25, 0xF1, 0x17, 0x18, 0x19, 0x1A, 0x26,
		0x27, 0x28, 0x29, 0x2A, 0x35, 0x36, 0x37, 0x38, 0x39, 0x3A, 0x43, 0x44,
		0x45, 0x46, 0x47, 0x48, 0x49, 0x4A, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58,
		0x59, 0x5A, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68, 0x69, 0x6A, 0x73, 0x74,
		0x75, 0x76, 0x77, 0x78, 0x79, 0x7A, 0x82, 0x83, 0x84, 0x85, 0x86, 0x87,
		0x88, 0x89, 0x8A, 0x92, 0x93, 0x94, 0x95, 0x96, 0x97, 0x98, 0x99, 0x9A,
		0xA2, 0xA3, 0xA4, 0xA5, 0xA6, 0xA7, 0xA8, 0xA9, 0xAA, 0xB2, 0xB3, 0xB4,
		0xB5, 0xB6, 0xB7, 0xB8, 0xB9, 0xBA, 0xC2, 0xC3, 0xC4, 0xC5, 0xC6, 0xC7,
		0xC8, 0xC9, 0xCA, 0xD2, 0xD3, 0xD4, 0xD5, 0xD6, 0xD7, 0xD8, 0xD9, 0xDA,
		0xE2, 0xE3, 0xE4, 0xE5, 0xE6, 0xE7, 0xE8, 0xE9, 0xEA, 0xF2, 0xF3, 0xF4,
		0xF5, 0xF6, 0xF7, 0xF8, 0xF9, 0xFA
	};
	// DHT - Define Huffman table
	PushJpegData16(0xFF'C4);
	PushJpegData16(
		2 + sizeof(HuffmanLut0) + sizeof(HuffmanLut1) + sizeof(HuffmanLut2)
		+ sizeof(HuffmanLut3)
	); // Length
	PushJpegBytes(std::as_bytes(std::span(HuffmanLut0)));
	PushJpegBytes(std::as_bytes(std::span(HuffmanLut1)));
	if( JssfChannels > 1 )
	{
		PushJpegBytes(std::as_bytes(std::span(HuffmanLut2)));
		PushJpegBytes(std::as_bytes(std::span(HuffmanLut3)));
	}

	// SOF0 - Start of frame(Baseline DCT)
	PushJpegData16(0xFF'C0);
	PushJpegData16(8 + (JssfChannels * 3));
	PushJpegData8(0x8);          // Precision
	PushJpegData16(JssfHeight);  // Height
	PushJpegData16(JssfWidth);   // Width
	PushJpegData8(JssfChannels); // Channels

	for( std::size_t ChannelIndex = 0; ChannelIndex < JssfChannels;
		 ++ChannelIndex )
	{
		// Component Id
		PushJpegData8(ChannelIndex + 1);

		// Sampling Factor
		// Might need to be Y:0x22 Cb:0x11 Cr:0x11?
		PushJpegData8(0x11);

		// Quantization Table Index
		// Should be Y:0 Cb:1 Cr:1
		PushJpegData8(ChannelIndex != 0);
	}

	// DRI - Define restart interval
	PushJpegData16(0xFF'DD);
	PushJpegData16(0x0004); // Length
	// Number of MCUs between RSTn markers
	// These are 8x8 tiles, so be sure to round up
	PushJpegData16((JssfWidth + 7) / 8);

	// SOS - Start of scan
	PushJpegData16(0xFF'DA);
	PushJpegData16(6 + (JssfChannels * 2)); // Length
	PushJpegData8(JssfChannels);            // Components
	for( std::size_t ChannelIndex = 0; ChannelIndex < JssfChannels;
		 ++ChannelIndex )
	{
		// Component Id
		PushJpegData8(ChannelIndex + 1);

		// Huffman Table index
		// Should be Y:0x00 Cb:0x11 Cr:0x11
		PushJpegData8(ChannelIndex == 0 ? 0x00 : 0x11);
	}

	// Start of spectral/predictor selection
	PushJpegData8(0x00);
	// End of spectral/predictor selection
	PushJpegData8(0x3F);
	// Successive approximation hi:lo
	PushJpegData8(0x0'0);

	// Each row of MCU is made of 8x8 tiles, rounded up
	const std::size_t McuCount = (JssfHeight + 7) / 8;
	for( std::size_t McuRowIndex = 0; McuRowIndex < McuCount; ++McuRowIndex )
	{
		// Length of the MCU bit stream
		const std::uint16_t McuRowSize = ReadType<std::uint16_t>(JssfBytes);
		assert(JssfBytes.size_bytes() >= McuRowSize);

		// Entropy encoded data
		const std::span<const std::byte> McuData = JssfBytes.first(McuRowSize);
		JssfBytes = JssfBytes.subspan(McuRowSize);

		// Insert a row of entropy data
		JpegData.insert(JpegData.end(), McuData.begin(), McuData.end());

		// Insert a restart marker to move on to the next row
		// RSTm - Restart with modulo
		if( McuRowIndex < (McuCount - 1) )
		{
			PushJpegData16(0xFF'D0 | (McuRowIndex & 0b111));
		}
	}

	// EOI - End of image
	PushJpegData16(0xFF'D9);

	return JpegData;
}

std::tuple<std::vector<std::byte>, std::uint32_t, std::uint32_t>
	ExtractJssfToJpeg(std::span<const std::byte> JssfTableData)
{
	const std::uint32_t Width  = ReadType<std::uint32_t>(JssfTableData);
	const std::uint32_t Height = ReadType<std::uint32_t>(JssfTableData);
	(void)Width;
	(void)Height;

	const sai2::BlobDataType Format
		= ReadType<sai2::BlobDataType>(JssfTableData);
	assert(Format == sai2::BlobDataType::Jssf);

	const std::size_t JssfDataSize = JssfTableData.size_bytes();
	(void)JssfDataSize;

	const std::uint16_t JssfWidth    = ReadType<std::uint16_t>(JssfTableData);
	const std::uint16_t JssfHeight   = ReadType<std::uint16_t>(JssfTableData);
	const std::uint16_t JssfChannels = ReadType<std::uint16_t>(JssfTableData);

	std::vector<std::byte> JpegData
		= ConvertJssfToJpeg(JssfTableData, JssfWidth, JssfHeight, JssfChannels);

	if( JpegData.empty() )
	{
		return std::make_tuple(std::vector<std::byte>{}, 0, 0);
	}

	return std::make_tuple(std::move(JpegData), JssfWidth, JssfHeight);
}

std::tuple<std::vector<std::byte>, std::uint32_t, std::uint32_t>
	ExtractDpcmToBGRA(
		const CanvasHeader& Header, std::span<const std::byte> DpcmTableData
	)
{

	const sai2::BlobDataType Format
		= ReadType<sai2::BlobDataType>(DpcmTableData);
	assert(Format == sai2::BlobDataType::DeltaPixelsCompressed);

	// Total blob size in bytes
	// const std::uint32_t BytesSize = ReadType<std::uint32_t>(Bytes);

	// 3 channels minimum, four if the header indicates that the canvas
	// uses a transparent background
	const std::uint32_t ThumbnailChannels
		= ((((Header.CanvasBackgroundFlags & 7) == 0)) != 0) + 3;

	constexpr std::uint32_t TileSize = 256u;

	const std::uint32_t Width  = Header.Width;
	const std::uint32_t Height = Header.Height;

	const std::uint32_t TilesX     = (Width + (TileSize - 1)) / TileSize;
	const std::uint32_t TilesY     = (Height + (TileSize - 1)) / TileSize;
	const std::uint32_t TilesCount = TilesX * TilesY;

	// Read tile byte sizes
	std::vector<std::uint32_t> TileSizes;

	TileSizes.reserve(TilesCount);
	for( std::size_t TileIndex2D = 0; TileIndex2D < TilesCount; ++TileIndex2D )
	{
		TileSizes.emplace_back(ReadType<std::uint32_t>(DpcmTableData));
	}

	std::vector<std::byte> NewImage(Width * Height * sizeof(std::uint32_t));

	std::span<std::uint32_t> ThumbnailImage(
		reinterpret_cast<std::uint32_t*>(NewImage.data()), Width * Height
	);

	for( std::uint32_t CurTileYIndex = 0; CurTileYIndex < TilesY;
		 ++CurTileYIndex )
	{
		const std::uint32_t TileBegY  = CurTileYIndex * TileSize;
		const std::uint32_t TileEndY  = std::min(TileBegY + TileSize, Height);
		const std::uint32_t TileSizeY = TileEndY - TileBegY;

		std::array<std::uint32_t, 256> CompositeRow = {};
		CompositeRow.fill(0);

		std::uint32_t CurTileXIndex = 0;
		for( ; CurTileXIndex < TilesX; ++CurTileXIndex )
		{
			const std::uint32_t TileDataSize
				= TileSizes[(CurTileYIndex * TilesX) + CurTileXIndex];

			// Read compressed tile row data
			std::span<const std::byte> CurTileBytes
				= DpcmTableData.first(TileDataSize);

			const std::uint16_t TileChecksum
				= ReadType<std::uint16_t>(CurTileBytes);
			// High byte should equal Tile Index X
			assert(static_cast<std::uint16_t>(TileChecksum >> 8) == CurTileXIndex);

			const std::uint32_t TileBegX = CurTileXIndex * TileSize;
			const std::uint32_t TileEndX = std::min(TileBegX + TileSize, Width);
			const std::uint32_t TileSizeX = TileEndX - TileBegX;

			const std::uint32_t RowReadSize = 3 * ThumbnailChannels * TileSizeX;
			assert(DpcmTableData.size_bytes() >= RowReadSize);

			// AA|RR|GG|BB / BB|GG|RR|AA
			std::span<std::uint32_t> DestImage(ThumbnailImage);
			DestImage = DestImage.subspan(TileBegX + (TileBegY * Width));
			std::span<const std::uint32_t> PreviousRow(CompositeRow);

			/// Compressed rows
			for( std::uint32_t CurTileRowIndex = 0; CurTileRowIndex < TileSizeY;
				 ++CurTileRowIndex )
			{
				// Decompress row
				std::array<std::int16_t, 256 * 4> RowDelta16;
				RowDelta16.fill(-1);
				const std::size_t ConsumedBytes = sai2::UnpackDeltaRLE16(
					CurTileBytes, RowDelta16, TileSizeX, 4, ThumbnailChannels
				);
				assert(ConsumedBytes > 0);

				// Row to write to
				std::span<std::uint32_t> TileRowData32
					= DestImage.subspan(CurTileRowIndex * Width);

				sai2::DeltaUnpackRow16Bpc(
					TileRowData32.data(), PreviousRow.data(),
					(uint64_t*)RowDelta16.data(), TileSizeX
				);

				PreviousRow = TileRowData32;

				// Offset by the number of fully consumed bytes
				CurTileBytes = CurTileBytes.subspan(ConsumedBytes);
			}
			// Expected to use all bytes exactly
			assert(CurTileBytes.size_bytes() == 0);

			// Next Tile data
			DpcmTableData = DpcmTableData.subspan(TileDataSize);
		}

		const std::uint16_t TileChecksum
			= ReadType<std::uint16_t>(DpcmTableData);
		assert(static_cast<std::uint16_t>(TileChecksum >> 8) == CurTileXIndex);
	}

	if( ThumbnailChannels == 3 )
	{
		// Fill alpha(for now)
		for( std::uint32_t& Pixel : ThumbnailImage )
		{
			Pixel |= 0xFF'00'00'00;
		}
	}

	return std::make_tuple(std::move(NewImage), Width, Height);
}

bool ParseLayerDescriptor(
	std::span<const std::byte> Blob, LayerDescriptor& Out,
	std::span<const std::byte>* LayerRecords
)
{
	if( Blob.size_bytes() < sizeof(LayerDescriptor) )
	{
		return false;
	}

	const LayerDescriptor& Header
		= *reinterpret_cast<const LayerDescriptor*>(Blob.data());

	// Must start with the "layr" tag
	if( Header.Type != CanvasDataType::Layer )
	{
		return false;
	}

	Out = Header;

	if( LayerRecords != nullptr )
	{
		*LayerRecords = Blob.subspan(sizeof(LayerDescriptor));
	}

	return true;
}

std::uint32_t LayerTypeTag(LayerType Type)
{
	switch( Type )
	{
	case LayerType::Mask:
		return TagLE("mask");
	case LayerType::LayerMask:
		return TagLE("lmsk");
	case LayerType::Folder:
		return TagLE("fold");
	case LayerType::Pattern:
		return TagLE("patt");
	case LayerType::Linework:
		return TagLE("liwk");
	case LayerType::Shape:
		return TagLE("shap");
	case LayerType::Text:
		return TagLE("text");
	case LayerType::NGrid:
		return TagLE("ngrd");
	case LayerType::Perspective:
		return TagLE("pers");
	case LayerType::Grid:
		return TagLE("grid");
	case LayerType::Symmetry:
		return TagLE("symm");
	case LayerType::Ruler:
		return TagLE("rulr");
	case LayerType::Normal:
	case LayerType::Unknown:
	default:
		return TagLE("norm");
	}
}

LayerType LayerTypeFromTag(std::uint32_t Tag)
{
	switch( Tag )
	{
	case TagLE("mask"):
		return LayerType::Mask;
	case TagLE("lmsk"):
		return LayerType::LayerMask;
	case TagLE("fold"):
		return LayerType::Folder;
	case TagLE("patt"):
		return LayerType::Pattern;
	case TagLE("liwk"):
		return LayerType::Linework;
	case TagLE("shap"):
		return LayerType::Shape;
	case TagLE("text"):
		return LayerType::Text;
	case TagLE("ngrd"):
		return LayerType::NGrid;
	case TagLE("pers"):
		return LayerType::Perspective;
	case TagLE("grid"):
		return LayerType::Grid;
	case TagLE("symm"):
		return LayerType::Symmetry;
	case TagLE("rulr"):
		return LayerType::Ruler;
	default:
		return LayerType::Normal;
	}
}

LayerType LayerTypeFromCode(std::uint8_t Code)
{
	switch( Code )
	{
	case 1:
		return LayerType::Mask;
	case 2:
		return LayerType::LayerMask;
	case 3:
		return LayerType::Folder;
	case 4:
		return LayerType::Normal;
	case 5:
		return LayerType::Pattern;
	case 6:
		return LayerType::Linework;
	case 7:
		return LayerType::Shape;
	case 8:
		return LayerType::Text;
	case 9:
		return LayerType::NGrid;
	case 10:
		return LayerType::Perspective;
	case 11:
		return LayerType::Grid;
	case 12:
		return LayerType::Symmetry;
	case 13:
		return LayerType::Ruler;
	default:
		return LayerType::Unknown;
	}
}

const char* LayerTypeName(LayerType Type)
{
	switch( Type )
	{
	case LayerType::Mask:
		return "mask";
	case LayerType::LayerMask:
		return "lmsk";
	case LayerType::Folder:
		return "fold";
	case LayerType::Normal:
		return "norm";
	case LayerType::Pattern:
		return "patt";
	case LayerType::Linework:
		return "liwk";
	case LayerType::Shape:
		return "shap";
	case LayerType::Text:
		return "text";
	case LayerType::NGrid:
		return "ngrd";
	case LayerType::Perspective:
		return "pers";
	case LayerType::Grid:
		return "grid";
	case LayerType::Symmetry:
		return "symm";
	case LayerType::Ruler:
		return "rulr";
	case LayerType::Unknown:
	default:
		return "?";
	}
}

BintoneShape BintoneShapeFromTag(std::uint32_t ShapeTag)
{
	switch( ShapeTag )
	{
	case TagLE("grai"):
		return BintoneShape::Grain;
	case TagLE("diam"):
		return BintoneShape::Diamond;
	case TagLE("elli"):
		return BintoneShape::Ellipse;
	case TagLE("line"):
		return BintoneShape::Line;
	case TagLE("squa"):
		return BintoneShape::Square;
	case TagLE("cros"):
		return BintoneShape::Cross;
	case TagLE("roun"):
	default:
		return BintoneShape::Round;
	}
}

const char* BintoneShapeName(BintoneShape Shape)
{
	switch( Shape )
	{
	case BintoneShape::Grain:
		return "grai";
	case BintoneShape::Diamond:
		return "diam";
	case BintoneShape::Ellipse:
		return "elli";
	case BintoneShape::Line:
		return "line";
	case BintoneShape::Square:
		return "squa";
	case BintoneShape::Cross:
		return "cros";
	case BintoneShape::Round:
	default:
		return "roun";
	}
}

bool ParseFringeRecord(std::span<const std::byte> Data, FringeEffect& Out)
{
	if( Data.size_bytes() < sizeof(FringeEffect) )
	{
		return false;
	}

	std::memcpy(&Out, Data.data(), sizeof(FringeEffect));
	return true;
}

bool ParseColBinRecord(std::span<const std::byte> Data, ColBinEffect& Out)
{
	if( Data.size_bytes() < sizeof(ColBinEffect) )
	{
		return false;
	}

	std::memcpy(&Out, Data.data(), sizeof(ColBinEffect));
	return true;
}

bool ParseBintoneRecord(std::span<const std::byte> Data, BintoneEffect& Out)
{
	if( Data.size_bytes() < sizeof(BintoneEffect) )
	{
		return false;
	}

	std::memcpy(&Out, Data.data(), sizeof(BintoneEffect));
	return true;
}

bool ParseLayerTextureRecord(
	std::span<const std::byte> Data, LayerTextureEffect& Out
)
{
	if( Data.size_bytes() < (sizeof(std::uint16_t) * 4) )
	{
		return false;
	}

	std::span<const std::byte> Bytes = Data;

	Out              = LayerTextureEffect{};
	Out.Strength     = ReadType<std::uint16_t>(Bytes);
	Out.Scale        = ReadType<std::uint16_t>(Bytes);
	Out.Invert       = ReadType<std::uint16_t>(Bytes) != 0;
	const std::uint16_t Length = ReadType<std::uint16_t>(Bytes);

	if( Length >= 0x100 )
	{
		return false;
	}

	if( Bytes.size_bytes() < std::size_t(Length) * sizeof(std::uint16_t) )
	{
		return false;
	}

	Out.Path.reserve(Length);
	for( std::uint16_t i = 0; i < Length; ++i )
	{
		Out.Path.push_back(char16_t(ReadType<std::uint16_t>(Bytes)));
	}

	return true;
}

bool ParseLayerRecords(
	std::span<const std::byte> Data, std::vector<LayerRecord>& Out
)
{
	Out.clear();

	std::span<const std::byte> Bytes = Data;
	for( ;; )
	{
		if( Bytes.size_bytes() < sizeof(std::uint32_t) )
		{
			return false;
		}

		const std::uint32_t Tag = ReadType<std::uint32_t>(Bytes);

		// Zero tag terminates the record stream
		if( Tag == 0 )
		{
			return true;
		}

		if( Bytes.size_bytes() < sizeof(std::uint32_t) )
		{
			return false;
		}

		const std::uint32_t Size = ReadType<std::uint32_t>(Bytes);
		if( Bytes.size_bytes() < Size )
		{
			return false;
		}

		LayerRecord Record;
		Record.Tag  = Tag;
		Record.Data = Bytes.first(Size);
		Out.push_back(Record);

		Bytes = Bytes.subspan(Size);
	}
}

bool ParseLayerMask(std::span<const std::byte> Data, LayerMask& Out)
{
	if( Data.size_bytes() < sizeof(LayerMask) )
	{
		return false;
	}

	std::memcpy(&Out, Data.data(), sizeof(LayerMask));
	return true;
}

bool ParseLayerMaskOrigin(std::span<const std::byte> Data, MaskOrigin& Out)
{
	if( Data.size_bytes() < sizeof(MaskOrigin) )
	{
		return false;
	}

	std::memcpy(&Out, Data.data(), sizeof(MaskOrigin));
	return true;
}

bool ParseLayerMaskIds(
	std::span<const std::byte> LmskData, std::vector<std::uint32_t>& Out
)
{
	Out.clear();

	LayerMask Mask{};
	if( !ParseLayerMask(LmskData, Mask) )
	{
		return false;
	}

	Out.push_back(Mask.LayerID);
	return true;
}

bool ParseLayerName(
	std::span<const std::byte> NameData, std::u16string& Out
)
{
	Out.clear();

	if( NameData.size_bytes() < sizeof(std::uint16_t) )
	{
		return false;
	}

	std::span<const std::byte> Bytes  = NameData;
	const std::uint16_t        Length = ReadType<std::uint16_t>(Bytes);

	// sai2 stores at most 0xFF UTF-16 code units
	if( Length >= 0x100 )
	{
		return false;
	}

	if( Bytes.size_bytes() < std::size_t(Length) * sizeof(std::uint16_t) )
	{
		return false;
	}

	Out.reserve(Length);
	for( std::uint16_t i = 0; i < Length; ++i )
	{
		Out.push_back(char16_t(ReadType<std::uint16_t>(Bytes)));
	}

	return true;
}

std::u16string FormatLayerDisplayName(
	std::u16string_view BaseName, std::uint32_t NameNumber
)
{
	std::u16string Result(BaseName);
	if( NameNumber == 0 )
	{
		return Result;
	}

	const bool Parenthesized
		= (NameNumber & LayerNameNumberParenthesized) != 0;
	const std::uint32_t Number = NameNumber & ~LayerNameNumberParenthesized;

	const std::string Digits = std::to_string(Number);
	Result.reserve(Result.size() + Digits.size() + (Parenthesized ? 2u : 0u));
	if( Parenthesized )
	{
		Result.push_back(u'(');
	}
	for( char Ch : Digits )
	{
		Result.push_back(static_cast<char16_t>(Ch));
	}
	if( Parenthesized )
	{
		Result.push_back(u')');
	}

	return Result;
}

bool ParseFloatingRegion(
	std::span<const std::byte> Data, FloatingRegion& Out
)
{
	if( Data.size_bytes() < sizeof(FloatingRegion) )
	{
		return false;
	}

	Out = *reinterpret_cast<const FloatingRegion*>(Data.data());
	return true;
}

bool ParseFloatingOrigin(
	std::span<const std::byte> Data, FloatingOrigin& Out
)
{
	if( Data.size_bytes() < sizeof(FloatingOrigin) )
	{
		return false;
	}

	Out = *reinterpret_cast<const FloatingOrigin*>(Data.data());
	return true;
}

bool ParsePixelRowSegments(
	std::span<const std::byte> Row, std::vector<PixelRowSegment>& Out,
	std::uint8_t ColorBytes
)
{
	Out.clear();

	std::span<const std::byte> Bytes = Row;
	for( ;; )
	{
		if( Bytes.size_bytes() < sizeof(std::uint16_t) )
		{
			return false;
		}

		const std::uint16_t Control
			= ReadType<std::uint16_t>(Bytes);
		const std::uint8_t Byte0 = std::uint8_t(Control & 0xFFu);
		const std::uint8_t Byte1 = std::uint8_t(Control >> 8);

		// Control word is always prefixed with 0xFF
		if( Byte0 != 0xFFu )
		{
			return false;
		}

		PixelRowSegment Segment{};
		Segment.Nibble = std::uint8_t(Byte1 & 0x0Fu);

		switch( Byte1 & 0xF0u )
		{
		case 0x00: // Skip
		{
			if( Bytes.size_bytes() < sizeof(std::uint16_t) )
			{
				return false;
			}
			Segment.Type = PixelSegmentType::Skip;
			Segment.Size = ReadType<std::uint16_t>(Bytes);
			break;
		}
		case 0x50: // Single color pixel
		{
			if( (ColorBytes == 0) || (Bytes.size_bytes() < ColorBytes) )
			{
				return false;
			}
			Segment.Type    = PixelSegmentType::Color;
			Segment.Size    = ColorBytes;
			Segment.Payload = Bytes.first(ColorBytes);
			Bytes           = Bytes.subspan(ColorBytes);
			break;
		}
		case 0xA0: // RLE strip
		{
			if( Bytes.size_bytes() < sizeof(std::uint16_t) )
			{
				return false;
			}
			Segment.Type = PixelSegmentType::Data;
			Segment.Size = ReadType<std::uint16_t>(Bytes);
			if( Bytes.size_bytes() < Segment.Size )
			{
				return false;
			}
			Segment.Payload = Bytes.first(Segment.Size);
			Bytes           = Bytes.subspan(Segment.Size);
			break;
		}
		case 0xF0: // End of row
		{
			Segment.Type = PixelSegmentType::End;
			Out.push_back(Segment);
			return Bytes.size_bytes() == 0;
		}
		default:
			return false;
		}

		Out.push_back(Segment);
	}
}

bool GuessPixelBlobHeight(
	std::span<const std::byte> Blob, std::uint32_t& OutHeight
)
{
	if( Blob.size_bytes() < (2 * sizeof(std::uint32_t)) )
	{
		return false;
	}

	std::span<const std::byte> Bytes  = Blob;
	const BlobDataType         Type = ReadType<BlobDataType>(Bytes);
	if( Type != BlobDataType::Raw && Type != BlobDataType::DeltaPixelsCompressed )
	{
		return false;
	}

	const std::size_t TotalSize = Blob.size_bytes();
	std::uint64_t     Sum       = 0;

	// Walk the row-size table until the sum accounts for the payload
	for( std::size_t Row = 1;; ++Row )
	{
		const std::size_t TableBytes
			= sizeof(BlobDataType) + Row * sizeof(std::uint32_t);
		if( TableBytes > TotalSize )
		{
			return false;
		}

		Sum += ReadType<std::uint32_t>(Bytes);

		const std::uint64_t Payload = TotalSize - TableBytes;
		const std::uint64_t Diff
			= (Sum < Payload) ? (Payload - Sum) : (Sum - Payload);

		// Allow a few bytes of trailing padding
		if( Diff <= 3 )
		{
			OutHeight = std::uint32_t(Row);
			return true;
		}
	}
}

std::vector<std::byte> DecodePixelSegment(
	std::span<const std::byte> Payload, std::uint32_t PixelCount,
	std::uint8_t Channels, std::span<const std::uint32_t> PreviousRow
)
{
	if( PixelCount == 0 || Payload.empty() )
	{
		return {};
	}

	std::vector<std::int16_t> Deltas(std::size_t(PixelCount) * 4, 0);

	const std::size_t Consumed = UnpackDeltaRLE16(
		Payload, Deltas, PixelCount, 4, Channels
	);
	if( Consumed == 0 )
	{
		return {};
	}

	std::vector<std::uint32_t> Pixels(PixelCount, 0);

	if( PreviousRow.size() >= PixelCount )
	{
		sai2::DeltaUnpackRow16Bpc(
			Pixels.data(), PreviousRow.data(),
			reinterpret_cast<const std::uint64_t*>(Deltas.data()), PixelCount
		);
	}
	else
	{
		std::vector<std::uint32_t> Zeros(PixelCount, 0);
		sai2::DeltaUnpackRow16Bpc(
			Pixels.data(), Zeros.data(),
			reinterpret_cast<const std::uint64_t*>(Deltas.data()), PixelCount
		);
	}

	std::vector<std::byte> Result(PixelCount * sizeof(std::uint32_t));
	std::memcpy(Result.data(), Pixels.data(), Result.size());
	return Result;
}

bool ParseMaskBlob(std::span<const std::byte> Blob, MaskBlob& Out)
{
	std::span<const std::byte> Bytes = Blob;

	if( Bytes.size_bytes() < sizeof(MaskHeader) )
	{
		return false;
	}

	Out = MaskBlob{};
	Out.Header = *reinterpret_cast<const MaskHeader*>(Bytes.data());
	Bytes = Bytes.subspan(sizeof(MaskHeader));

	// Records: {u32 tag; u32 size; size bytes payload}, zero tag terminates
	for( ;; )
	{
		if( Bytes.size_bytes() < sizeof(std::uint32_t) )
		{
			return false;
		}

		const std::uint32_t Tag = ReadType<std::uint32_t>(Bytes);
		if( Tag == 0 )
		{
			break;
		}

		if( Bytes.size_bytes() < sizeof(std::uint32_t) )
		{
			return false;
		}
		const std::uint32_t Size = ReadType<std::uint32_t>(Bytes);

		if( Bytes.size_bytes() < Size )
		{
			return false;
		}

		MaskRecord Record;
		Record.Tag  = Tag;
		Record.Size = Size;
		Record.Data = Bytes.first(Size);
		Out.Records.push_back(Record);

		if( Tag == TagLE("morg")
			&& Record.Data.size_bytes() >= sizeof(MaskOrigin) )
		{
			std::memcpy(
				&Out.Origin, Record.Data.data(), sizeof(MaskOrigin)
			);
			Out.HasOrigin = true;
		}

		Bytes = Bytes.subspan(Size);
	}

	Out.Tail = 0;
	if( Bytes.size_bytes() >= sizeof(std::uint32_t) )
	{
		Out.Tail = ReadType<std::uint32_t>(Bytes);
	}

	return true;
}

bool ParsePixelBlob(
	std::span<const std::byte> Blob, std::uint32_t Height, PixelBlob& Out
)
{
	std::span<const std::byte> Bytes = Blob;

	if( Bytes.size_bytes() < sizeof(std::uint32_t) )
	{
		return false;
	}

	const BlobDataType Type = ReadType<BlobDataType>(Bytes);

	if( Type != BlobDataType::Raw && Type != BlobDataType::DeltaPixelsCompressed )
	{
		return false;
	}

	// Per-row byte-size table, one u32 per row of the surrounding layer
	const std::size_t RowSizesBytes = std::size_t(Height) * sizeof(std::uint32_t);
	if( Bytes.size_bytes() < RowSizesBytes )
	{
		return false;
	}

	Out.Type = Type;
	Out.RowSizes = std::span<const std::uint32_t>(
		reinterpret_cast<const std::uint32_t*>(Bytes.data()), Height
	);
	Out.Rows = Bytes.subspan(RowSizesBytes);

	return true;
}

namespace
{

// Decodes one Color segment payload into a packed BGRA8 pixel.
// 4 channels: 8 bytes, 16bpc B,G,R,A little-endian.
// 1 channel : 2 bytes, treated as white with the given alpha.
std::uint32_t DecodePixelColor(
	std::span<const std::byte> Color, std::uint8_t Channels
)
{
	auto ByteAt = [Color](std::size_t Index) -> std::uint32_t
	{
		return std::uint32_t(Color[Index]);
	};

	if( Channels >= 4 && Color.size_bytes() >= 8 )
	{
		return (ByteAt(1) << 0) | (ByteAt(3) << 8) | (ByteAt(5) << 16)
			 | (ByteAt(7) << 24);
	}

	return 0x00FFFFFFu | (ByteAt(1) << 24);
}

void FillPixelTile(
	std::vector<std::byte>& Image, std::uint32_t PixelWidth,
	std::uint32_t TileX, std::uint32_t TileY, std::uint32_t Pixel
)
{
	const std::size_t Stride = std::size_t(PixelWidth) * 4;
	for( std::uint32_t Y = 0; Y < PixelTileSize; ++Y )
	{
		std::byte* RowPtr
			= Image.data()
			  + std::size_t(TileY * PixelTileSize + Y) * Stride
			  + std::size_t(TileX) * PixelTileSize * 4;
		for( std::uint32_t X = 0; X < PixelTileSize; ++X )
		{
			std::memcpy(RowPtr + std::size_t(X) * 4, &Pixel, 4);
		}
	}
}

// Attempts to parse every row of the blob with the given Color segment size
// and to decompress every Data segment with the given channel count.
bool TryPixelChannels(
	std::span<const std::byte> Blob, std::uint32_t Height,
	std::uint8_t ColorBytes, std::uint8_t Channels
)
{
	PixelBlob Pixel{};
	if( !ParsePixelBlob(Blob, Height, Pixel) )
	{
		return false;
	}

	std::size_t Offset = 0;
	for( std::uint32_t Row = 0; Row < Height; ++Row )
	{
		const std::uint32_t RowSize = Pixel.RowSizes[Row];
		if( Offset + RowSize > Pixel.Rows.size_bytes() )
		{
			return false;
		}

		std::vector<PixelRowSegment> Segments;
		if( !ParsePixelRowSegments(
				Pixel.Rows.subspan(Offset, RowSize), Segments, ColorBytes
			) )
		{
			return false;
		}
		Offset += RowSize;

		for( const PixelRowSegment& Segment : Segments )
		{
			if( Segment.Type != PixelSegmentType::Data )
			{
				continue;
			}

			std::vector<std::int16_t> Deltas(
				std::size_t(PixelTilePixels) * 4, 0
			);
			const std::size_t Consumed = UnpackDeltaRLE16(
				Segment.Payload, Deltas, PixelTilePixels, 4, Channels
			);
			if( Consumed != Segment.Payload.size_bytes() )
			{
				return false;
			}
		}
	}

	return true;
}

} // namespace

std::uint8_t DetectPixelBlobChannels(std::span<const std::byte> Blob)
{
	std::uint32_t Height = 0;
	if( !GuessPixelBlobHeight(Blob, Height) )
	{
		return 4;
	}

	// RGBA 16bpc layer pixels: 8-byte Color segments, 4 input channels
	if( TryPixelChannels(Blob, Height, 8, 4) )
	{
		return 4;
	}

	// Single-channel 16bpc mask pixels: 2-byte Color segments, 1 channel
	if( TryPixelChannels(Blob, Height, 2, 1) )
	{
		return 1;
	}

	return 4;
}

bool GuessPixelTileWidth(
	std::span<const std::byte> Blob, std::uint32_t Height,
	std::uint32_t& OutWidth
)
{
	if( Height == 0 )
	{
		return false;
	}

	const std::uint8_t Channels = DetectPixelBlobChannels(Blob);

	PixelBlob Pixel{};
	if( !ParsePixelBlob(Blob, Height, Pixel) )
	{
		return false;
	}

	std::uint32_t Width = 0;
	std::size_t   Offset = 0;
	for( std::uint32_t Row = 0; Row < Height; ++Row )
	{
		const std::uint32_t RowSize = Pixel.RowSizes[Row];
		if( Offset + RowSize > Pixel.Rows.size_bytes() )
		{
			return false;
		}

		std::vector<PixelRowSegment> Segments;
		if( !ParsePixelRowSegments(
				Pixel.Rows.subspan(Offset, RowSize), Segments,
				std::uint8_t(Channels * 2)
			) )
		{
			return false;
		}
		Offset += RowSize;

		std::uint32_t RowTiles = 0;
		for( const PixelRowSegment& Segment : Segments )
		{
			RowTiles += (Segment.Type == PixelSegmentType::Skip)
							? std::uint32_t(Segment.Size) + 1
							: 1;
		}

		if( Row == 0 )
		{
			Width = RowTiles;
		}
		else if( RowTiles != Width )
		{
			return false;
		}
	}

	OutWidth = Width;
	return Width != 0;
}

bool DecodePixelBlobToBGRA(
	std::span<const std::byte> Blob, std::uint32_t TileWidth,
	std::uint32_t TileHeight, std::vector<std::byte>& OutBGRA,
	std::uint8_t Channels
)
{
	if( TileHeight == 0 )
	{
		return false;
	}

	if( TileWidth == 0
		&& !GuessPixelTileWidth(Blob, TileHeight, TileWidth) )
	{
		return false;
	}

	if( Channels == 0 )
	{
		Channels = DetectPixelBlobChannels(Blob);
	}

	PixelBlob Pixel{};
	if( !ParsePixelBlob(Blob, TileHeight, Pixel) )
	{
		return false;
	}

	const std::uint32_t PixelWidth  = TileWidth * PixelTileSize;
	const std::uint32_t PixelHeight = TileHeight * PixelTileSize;
	const std::size_t   Stride      = std::size_t(PixelWidth) * 4;

	OutBGRA.assign(std::size_t(PixelWidth) * PixelHeight * 4, std::byte{0});

	std::size_t Offset = 0;
	for( std::uint32_t TileY = 0; TileY < TileHeight; ++TileY )
	{
		const std::uint32_t RowSize = Pixel.RowSizes[TileY];
		if( Offset + RowSize > Pixel.Rows.size_bytes() )
		{
			return false;
		}

		std::vector<PixelRowSegment> Segments;
		if( !ParsePixelRowSegments(
				Pixel.Rows.subspan(Offset, RowSize), Segments,
				std::uint8_t(Channels * 2)
			) )
		{
			return false;
		}
		Offset += RowSize;

		std::uint32_t TileX = 0;
		for( const PixelRowSegment& Segment : Segments )
		{
			switch( Segment.Type )
			{
			case PixelSegmentType::Skip:
			{
				TileX += std::uint32_t(Segment.Size) + 1;
				break;
			}
			case PixelSegmentType::Color:
			{
				if( TileX >= TileWidth )
				{
					return false;
				}
				FillPixelTile(
					OutBGRA, PixelWidth, TileX, TileY,
					DecodePixelColor(Segment.Payload, Channels)
				);
				++TileX;
				break;
			}
			case PixelSegmentType::Data:
			{
				if( TileX >= TileWidth )
				{
					return false;
				}

				const std::vector<std::byte> Decoded = DecodePixelSegment(
					Segment.Payload, PixelTilePixels, Channels
				);
				if( Decoded.size() < std::size_t(PixelTilePixels) * 4 )
				{
					return false;
				}

				const std::byte* TilePixels = Decoded.data();
				for( std::uint32_t Y = 0; Y < PixelTileSize; ++Y )
				{
					std::byte* RowPtr
						= OutBGRA.data()
						  + std::size_t(TileY * PixelTileSize + Y) * Stride
						  + std::size_t(TileX) * PixelTileSize * 4;
					std::memcpy(
						RowPtr,
						TilePixels + std::size_t(Y) * PixelTileSize * 4,
						std::size_t(PixelTileSize) * 4
					);
				}
				++TileX;
				break;
			}
			case PixelSegmentType::End:
			{
				break;
			}
			}
		}

		// Every tile row must describe exactly TileWidth tiles
		if( TileX != TileWidth )
		{
			return false;
		}
	}

	return true;
}

} // namespace sai2




