#pragma once

#include "framework/test_suite.h"
#include "fixtures/sample_oracle.h"
#include "fixtures/wav_builder.h"
#include "wavplay/asio/sample_types.h"
#include "wavplay/audio/sample_format.h"
#include "wavplay/media/wav_reader.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <stdexcept>
#include <string>
#include <system_error>

namespace wavplay_test {

// Native 16-bit samples of a PCM16 WAV, through the product's planar read.
inline std::size_t read_pcm16(wavplay::media::WavReader& reader, std::span<std::int16_t> left,
    std::span<std::int16_t> right)
{
    return reader.read_planar(wavplay::audio::int16_le, std::as_writable_bytes(left), std::as_writable_bytes(right));
}

// Opening must refuse the WAV as malformed or unsupported and release it. An
// I/O failure is rethrown: a fixture that could not be opened would otherwise
// mask a parser accepting bad input.
inline void expect_wav_path_rejected(const char* name, const wchar_t* path)
{
    try {
        const wavplay::media::WavReader reader(path);
    } catch (const std::system_error&) {
        throw;
    } catch (const std::runtime_error&) {
        expect("rejected WAV released", probe_file_access(path, GENERIC_WRITE | DELETE), ERROR_SUCCESS);
        return;
    }
    fail(std::string(name) + ": expected rejection, got a valid reader");
}

inline void expect_wav_rejected(const char* name, const Bytes& bytes)
{
    TempFile file;
    expect_wav_path_rejected(name, file.write(bytes));
}

// RF64 sources, formats, sample data and byte checks shared by the container
// and reader suites.
struct Rf64Source {
    wavplay::audio::SampleFormat sample;
    bool extensible;
};

inline constexpr std::array rf64_sources{
    Rf64Source{wavplay::audio::int16_le, false}, Rf64Source{wavplay::audio::int24_le, false},
    Rf64Source{wavplay::audio::int32_le, false}, Rf64Source{wavplay::audio::int16_le, true},
    Rf64Source{wavplay::audio::int24_le, true}, Rf64Source{wavplay::audio::int24_in32_le, true},
    Rf64Source{wavplay::audio::int32_le, true}, Rf64Source{wavplay::audio::float32_le, false},
    Rf64Source{wavplay::audio::float32_le, true}};

inline Chunk rf64_format(const Rf64Source& source, std::uint8_t channels, std::uint32_t rate)
{
    const auto mask = channels == 1 ? 4U : 3U;
    if (source.sample == wavplay::audio::float32_le) {
        return source.extensible ? extensible_float32(channels, rate, mask) : float32(channels, rate);
    }
    return source.extensible ? extensible_pcm(channels, rate, source.sample.valid_bits,
        static_cast<std::uint8_t>(8 * source.sample.bytes()), mask) : pcm_integer(channels, rate, source.sample.valid_bits);
}

inline Chunk rf64_samples(const Rf64Source& source, std::uint8_t channels, std::size_t frames, std::size_t start = 0)
{
    if (source.sample == wavplay::audio::float32_le) { return float32_ramp(channels, frames, start); }
    return pcm_ramp(channels, frames, source.sample.valid_bits, start, source.sample == wavplay::audio::int24_in32_le);
}

// Only this independent byte oracle sees the fixture's sample representation.
// Requests include guards and, at EOF, an extra frame that must stay untouched.
inline void check_oracle_planar_read(wavplay::media::WavReader& reader, const Bytes& payload,
    const wavplay::audio::SampleFormat& source_sample, std::uint8_t channels, ASIOSampleType output_type,
    bool check_eof = false, const char* label = "sample bytes and guards")
{
    const auto input_bytes = source_sample.bytes();
    const auto frames = payload.size() / (channels * input_bytes);
    const bool floating = source_sample == wavplay::audio::float32_le;
    const auto output = *wavplay::asio::to_sample_format(output_type);
    expect("oracle container bytes", output.bytes(), output_sample_bytes(output_type));
    const auto count = (frames + (check_eof ? 1 : 0)) * output.bytes();
    Bytes left(count + 2, 0xa5), right(count + 4, 0xa5);
    const auto lspan = std::as_writable_bytes(std::span(left).subspan(1, count));
    const auto rspan = std::as_writable_bytes(std::span(right).subspan(3, count));
    expect("planar read exact frame count", reader.read_planar(output, lspan, rspan), frames);
    if (check_eof) { expect("EOF read leaves output unchanged", reader.read_planar(output, lspan, rspan), 0); }
    for (std::size_t channel = 0; channel < 2; ++channel) {
        const auto& actual = channel == 0 ? left : right;
        const std::size_t prefix = channel == 0 ? 1 : 3;
        for (std::size_t byte = 0; byte < actual.size(); ++byte) {
            unsigned expected = 0xa5;
            if (byte >= prefix && byte < prefix + frames * output.bytes()) {
                const auto frame = (byte - prefix) / output.bytes();
                const auto offset = (frame * channels + (channels == 1 ? 0 : channel)) * input_bytes +
                    (source_sample == wavplay::audio::int24_in32_le ? 1 : 0);
                expected = expected_output_sample(payload.data() + offset, source_sample.valid_bits, output_type, floating)
                    [(byte - prefix) % output.bytes()];
            }
            if (actual[byte] != expected) { expect(label, actual[byte], expected); }
        }
    }
}

inline void check_rf64_read(wavplay::media::WavReader& reader, const Chunk& data, const Rf64Source& source,
    std::uint8_t channels, bool final = false)
{
    const auto type = source.sample == wavplay::audio::float32_le ? ASIOSTFloat64MSB :
        source.sample.valid_bits == 16 ? ASIOSTInt16MSB :
        source.sample.valid_bits == 24 ? ASIOSTInt24MSB : ASIOSTInt32MSB;
    check_oracle_planar_read(reader, data.payload, source.sample, channels, type, final, "RF64 sample bytes and guards");
}

inline void set_rf64_u32(Bytes& bytes, std::size_t offset, std::uint32_t value)
{
    std::ranges::copy(le32(value), bytes.begin() + static_cast<std::ptrdiff_t>(offset));
}

inline void set_rf64_u64(Bytes& bytes, std::size_t offset, std::uint64_t value)
{
    std::ranges::copy(le64(value), bytes.begin() + static_cast<std::ptrdiff_t>(offset));
}

inline void lock_rf64_bytes(HANDLE handle, std::uint64_t offset, std::uint64_t count)
{
    lock_file_bytes(handle, offset, count);
}

} // namespace wavplay_test
