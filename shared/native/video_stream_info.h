// SPDX-License-Identifier: GPL-3.0-or-later
//
// Reads what the receiver needs from an H.264 or H.265 stream: where its units
// start, the picture size and the buffering limits. Shared by the Fire OS and
// Vega OS versions.

#ifndef VIDEO_STREAM_INFO_H
#define VIDEO_STREAM_INFO_H

#include <cstddef>
#include <cstdint>
#include <vector>

namespace streaminfo {

constexpr uint32_t kMaxSpsBlocks = 512;  // 8192 pixels: a larger SPS size is corrupt or hostile

// Finds the next Annex-B start code at or after pos. Returns its offset and
// sets startCodeLength to 3 or 4, or returns length when there is none.
inline size_t findStartCode(const uint8_t *data, size_t length, size_t pos, size_t *startCodeLength) {
    for (size_t i = pos; i + 3 <= length; ++i) {
        if (data[i] != 0 || data[i + 1] != 0) {
            continue;
        }
        if (data[i + 2] == 1) {
            *startCodeLength = 3;
            return i;
        }
        if (i + 4 <= length && data[i + 2] == 0 && data[i + 3] == 1) {
            *startCodeLength = 4;
            return i;
        }
    }
    *startCodeLength = 0;
    return length;
}

inline bool isParameterSet(uint8_t nalHeader, bool hevc) {
    if (hevc) {
        const int type = (nalHeader >> 1) & 0x3F;
        return type == 32 || type == 33 || type == 34;  // VPS, SPS, PPS
    }
    const int type = nalHeader & 0x1F;
    return type == 7 || type == 8;  // SPS, PPS
}

// Length of the run of parameter set NAL units at the start of an access unit.
inline size_t parameterSetPrefixLength(const uint8_t *data, size_t length, bool hevc) {
    size_t startCode = 0;
    size_t pos = findStartCode(data, length, 0, &startCode);
    if (pos != 0) {
        return 0;
    }
    size_t end = 0;
    while (pos < length) {
        const size_t header = pos + startCode;
        if (header >= length || !isParameterSet(data[header], hevc)) {
            break;
        }
        size_t nextStartCode = 0;
        const size_t next = findStartCode(data, length, header + 1, &nextStartCode);
        end = next;
        pos = next;
        startCode = nextStartCode;
    }
    return end;
}

// ---- H.264 SPS parsing, for the picture's true shape ----
//
// iOS sends each orientation at its own size: on a 1080p receiver, an
// iPhone in portrait arrives as 500x1080 and in landscape as 1920x888 (tested
// on a Fire TV Stick 4K Max, 18 Nov 2026). The Fire TV's MediaTek decoder
// reports its padded buffer (1920x1088) as the output size, so that cannot be
// used to shape the view. The SPS is the reliable source: it carries the
// coded size and cropping, plus a pixel aspect ratio if one is ever declared.

class BitReader {
public:
    explicit BitReader(const std::vector<uint8_t> &data) : data_(data) {}
    bool ok() const { return !overrun_; }
    size_t position() const { return pos_; }

    uint32_t bit() {
        if (pos_ >= data_.size() * 8) {
            overrun_ = true;
            return 0;
        }
        const uint32_t value = (data_[pos_ >> 3] >> (7 - (pos_ & 7))) & 1;
        ++pos_;
        return value;
    }

    uint32_t bits(int count) {
        uint32_t value = 0;
        for (int i = 0; i < count; ++i) {
            value = (value << 1) | bit();
        }
        return value;
    }

    uint32_t ue() {  // unsigned Exp-Golomb
        int zeros = 0;
        while (bit() == 0) {
            if (++zeros > 31 || overrun_) {
                overrun_ = true;
                return 0;
            }
        }
        return ((1u << zeros) - 1) + bits(zeros);
    }

    int32_t se() {  // signed Exp-Golomb
        const uint32_t k = ue();
        return (k & 1) ? static_cast<int32_t>((k + 1) / 2) : -static_cast<int32_t>(k / 2);
    }

    void skipScalingList(int size) {
        int last = 8;
        int next = 8;
        for (int j = 0; j < size; ++j) {
            if (next != 0) {
                next = (last + se() + 256) % 256;
            }
            last = next == 0 ? last : next;
        }
    }

private:
    const std::vector<uint8_t> &data_;
    size_t pos_ = 0;
    bool overrun_ = false;
};

struct SpsInfo {
    int width = 0;        // after cropping
    int height = 0;
    int sarWidth = 1;     // sample (pixel) aspect ratio
    int sarHeight = 1;
    bool hasSar = false;

    // Decoder buffering facts, for latency analysis.
    int profile = 0;
    int level = 0;
    int maxRefFrames = 0;
    int pocType = 0;
    bool vuiPresent = false;
    bool vuiParsed = false;          // false if the VUI could not be read to the end
    bool fullRange = false;
    int colourPrimaries = -1;
    int transfer = -1;
    int matrix = -1;
    bool bitstreamRestriction = false;
    int maxNumReorderFrames = -1;
    int maxDecFrameBuffering = -1;

    // For rewriting: the unescaped SPS payload and two bit positions in it.
    std::vector<uint8_t> rbsp;
    size_t vuiFlagPos = 0;            // vui_parameters_present_flag
    size_t restrictionFlagPos = 0;    // bitstream_restriction_flag (if the VUI was read)
};

class BitWriter {
public:
    void bit(uint32_t value) {
        if (bitPos_ == 0) bytes_.push_back(0);
        if (value) bytes_.back() |= static_cast<uint8_t>(0x80 >> bitPos_);
        bitPos_ = (bitPos_ + 1) & 7;
    }
    void bits(uint32_t value, int count) {
        for (int i = count - 1; i >= 0; --i) bit((value >> i) & 1);
    }
    void ue(uint32_t value) {
        const uint32_t coded = value + 1;
        int length = 0;
        for (uint32_t t = coded; t > 1; t >>= 1) ++length;
        bits(0, length);
        bits(coded, length + 1);
    }
    void trailingBits() {
        bit(1);
        while (bitPos_ != 0) bit(0);
    }
    const std::vector<uint8_t> &bytes() const { return bytes_; }

private:
    std::vector<uint8_t> bytes_;
    int bitPos_ = 0;
};

inline void skipHrdParameters(BitReader &br) {
    const uint32_t cpbCount = br.ue() + 1;
    br.bits(8);  // bit_rate_scale, cpb_size_scale
    for (uint32_t i = 0; i < cpbCount && i < 32; ++i) {
        br.ue();   // bit_rate_value_minus1
        br.ue();   // cpb_size_value_minus1
        br.bit();  // cbr_flag
    }
    br.bits(20);  // four 5-bit length fields
}

// nal points at the NAL header byte of an H.264 SPS (type 7).
inline bool parseH264Sps(const uint8_t *nal, size_t length, SpsInfo *out) {
    if (length < 4 || (nal[0] & 0x1F) != 7) {
        return false;
    }
    std::vector<uint8_t> rbsp;  // remove emulation prevention bytes (00 00 03)
    rbsp.reserve(length);
    int zeros = 0;
    for (size_t i = 1; i < length; ++i) {
        if (zeros >= 2 && nal[i] == 3) {
            zeros = 0;
            continue;
        }
        rbsp.push_back(nal[i]);
        zeros = nal[i] == 0 ? zeros + 1 : 0;
    }

    BitReader br(rbsp);
    const uint32_t profile = br.bits(8);
    br.bits(8);   // constraint flags
    out->profile = static_cast<int>(profile);
    out->level = static_cast<int>(br.bits(8));
    br.ue();      // seq_parameter_set_id
    uint32_t chroma = 1;
    bool separatePlanes = false;
    switch (profile) {
        case 100: case 110: case 122: case 244: case 44: case 83: case 86:
        case 118: case 128: case 138: case 139: case 134: case 135: {
            chroma = br.ue();
            if (chroma == 3) separatePlanes = br.bit();
            br.ue();   // bit_depth_luma_minus8
            br.ue();   // bit_depth_chroma_minus8
            br.bit();  // qpprime_y_zero_transform_bypass_flag
            if (br.bit()) {  // seq_scaling_matrix_present_flag
                const int lists = chroma != 3 ? 8 : 12;
                for (int i = 0; i < lists; ++i) {
                    if (br.bit()) br.skipScalingList(i < 6 ? 16 : 64);
                }
            }
            break;
        }
        default:
            break;
    }
    br.ue();  // log2_max_frame_num_minus4
    const uint32_t pocType = br.ue();
    out->pocType = static_cast<int>(pocType);
    if (pocType == 0) {
        br.ue();
    } else if (pocType == 1) {
        br.bit();
        br.se();
        br.se();
        const uint32_t cycle = br.ue();
        if (cycle > 255) return false;
        for (uint32_t i = 0; i < cycle; ++i) br.se();
    }
    out->maxRefFrames = static_cast<int>(br.ue());
    br.bit();  // gaps_in_frame_num_value_allowed_flag
    const uint32_t widthMbs = br.ue() + 1;
    const uint32_t heightMapUnits = br.ue() + 1;
    if (widthMbs == 0 || widthMbs > kMaxSpsBlocks || heightMapUnits == 0 || heightMapUnits > kMaxSpsBlocks) {
        return false;
    }
    const uint32_t frameMbsOnly = br.bit();
    if (!frameMbsOnly) br.bit();  // mb_adaptive_frame_field_flag
    br.bit();                     // direct_8x8_inference_flag
    uint32_t cropLeft = 0, cropRight = 0, cropTop = 0, cropBottom = 0;
    if (br.bit()) {
        cropLeft = br.ue();
        cropRight = br.ue();
        cropTop = br.ue();
        cropBottom = br.ue();
        const uint32_t limit = kMaxSpsBlocks * 16;
        if (cropLeft > limit || cropRight > limit || cropTop > limit || cropBottom > limit) {
            return false;
        }
    }
    const bool monochromeLike = chroma == 0 || separatePlanes;
    const int cropUnitX = monochromeLike ? 1 : (chroma == 3 ? 1 : 2);
    const int cropUnitY = (monochromeLike ? 1 : (chroma == 1 ? 2 : 1)) * static_cast<int>(2 - frameMbsOnly);
    out->width = static_cast<int>(widthMbs * 16) - cropUnitX * static_cast<int>(cropLeft + cropRight);
    out->height = static_cast<int>((2 - frameMbsOnly) * heightMapUnits * 16) - cropUnitY * static_cast<int>(cropTop + cropBottom);

    if (!br.ok() || out->width <= 0 || out->height <= 0) {
        return false;
    }

    // VUI. Everything below is optional information; a problem here does not
    // invalidate the picture size read above.
    out->vuiFlagPos = br.position();
    out->vuiPresent = br.bit();
    if (out->vuiPresent) {
        if (br.bit()) {  // aspect_ratio_info_present_flag
            static const int kSar[17][2] = {
                {0, 0}, {1, 1}, {12, 11}, {10, 11}, {16, 11}, {40, 33}, {24, 11}, {20, 11}, {32, 11},
                {80, 33}, {18, 11}, {15, 11}, {64, 33}, {160, 99}, {4, 3}, {3, 2}, {2, 1}};
            const uint32_t idc = br.bits(8);
            int sarWidth = 0, sarHeight = 0;
            if (idc == 255) {
                sarWidth = static_cast<int>(br.bits(16));
                sarHeight = static_cast<int>(br.bits(16));
            } else if (idc >= 1 && idc <= 16) {
                sarWidth = kSar[idc][0];
                sarHeight = kSar[idc][1];
            }
            if (br.ok() && sarWidth > 0 && sarHeight > 0) {
                out->sarWidth = sarWidth;
                out->sarHeight = sarHeight;
                out->hasSar = true;
            }
        }
        if (br.bit()) br.bit();  // overscan_info_present_flag, overscan_appropriate_flag
        if (br.bit()) {          // video_signal_type_present_flag
            br.bits(3);          // video_format
            out->fullRange = br.bit();
            if (br.bit()) {      // colour_description_present_flag
                out->colourPrimaries = static_cast<int>(br.bits(8));
                out->transfer = static_cast<int>(br.bits(8));
                out->matrix = static_cast<int>(br.bits(8));
            }
        }
        if (br.bit()) {          // chroma_loc_info_present_flag
            br.ue();
            br.ue();
        }
        if (br.bit()) {          // timing_info_present_flag
            br.bits(32);         // num_units_in_tick
            br.bits(32);         // time_scale
            br.bit();            // fixed_frame_rate_flag
        }
        const bool nalHrd = br.bit();
        if (nalHrd) skipHrdParameters(br);
        const bool vclHrd = br.bit();
        if (vclHrd) skipHrdParameters(br);
        if (nalHrd || vclHrd) br.bit();  // low_delay_hrd_flag
        br.bit();                        // pic_struct_present_flag
        out->restrictionFlagPos = br.position();
        out->bitstreamRestriction = br.bit();
        if (out->bitstreamRestriction) {
            br.bit();  // motion_vectors_over_pic_boundaries_flag
            br.ue();   // max_bytes_per_pic_denom
            br.ue();   // max_bits_per_mb_denom
            br.ue();   // log2_max_mv_length_horizontal
            br.ue();   // log2_max_mv_length_vertical
            out->maxNumReorderFrames = static_cast<int>(br.ue());
            out->maxDecFrameBuffering = static_cast<int>(br.ue());
        }
    }
    out->vuiParsed = br.ok();
    out->rbsp = std::move(rbsp);
    return true;
}

// Builds a copy of an H.264 SPS NAL (header byte included, no start code)
// whose VUI declares max_num_reorder_frames = 0. Without that declaration a
// decoder must assume frames can be reordered and holds several back before
// output, releasing them in bursts. Only valid for senders that never
// reorder frames: iOS sent only I and P frames in testing. Moonlight applies
// the same fix on Android 8 and later.
inline bool buildNoReorderSps(const uint8_t *nal, size_t length, std::vector<uint8_t> *out) {
    SpsInfo sps;
    if (!parseH264Sps(nal, length, &sps) || (sps.vuiPresent && !sps.vuiParsed)) {
        return false;
    }
    BitReader source(sps.rbsp);
    BitWriter writer;
    const size_t copyBits = sps.vuiPresent ? sps.restrictionFlagPos : sps.vuiFlagPos;
    for (size_t i = 0; i < copyBits; ++i) {
        writer.bit(source.bit());
    }
    if (!sps.vuiPresent) {
        writer.bit(1);      // vui_parameters_present_flag
        writer.bits(0, 8);  // aspect ratio, overscan, video signal, chroma location, timing,
                            // NAL HRD, VCL HRD and pic_struct: all absent
    }
    writer.bit(1);   // bitstream_restriction_flag
    writer.bit(1);   // motion_vectors_over_pic_boundaries_flag
    writer.ue(2);    // max_bytes_per_pic_denom (default)
    writer.ue(1);    // max_bits_per_mb_denom (default)
    writer.ue(15);   // log2_max_mv_length_horizontal
    writer.ue(15);   // log2_max_mv_length_vertical
    writer.ue(0);    // max_num_reorder_frames
    writer.ue(static_cast<uint32_t>(sps.maxRefFrames > 0 ? sps.maxRefFrames : 1));  // max_dec_frame_buffering
    writer.trailingBits();

    out->clear();
    out->push_back(nal[0]);
    int zeros = 0;  // re-insert emulation prevention bytes
    for (const uint8_t b : writer.bytes()) {
        if (zeros >= 2 && b <= 3) {
            out->push_back(3);
            zeros = 0;
        }
        out->push_back(b);
        zeros = b == 0 ? zeros + 1 : 0;
    }

    // Check the result reads back as the same picture with the new promise.
    SpsInfo check;
    return parseH264Sps(out->data(), out->size(), &check) && check.width == sps.width &&
           check.height == sps.height && check.bitstreamRestriction && check.maxNumReorderFrames == 0 &&
           check.vuiParsed;
}

// Returns the slice type (0 P, 1 B, 2 I, 3 SP, 4 SI) of the first slice in an
// H.264 slice NAL (types 1 and 5), or -1 if it is not the start of a picture.
inline int h264SliceType(const uint8_t *nal, size_t length) {
    const int nalType = nal[0] & 0x1F;
    if ((nalType != 1 && nalType != 5) || length < 2) {
        return -1;
    }
    std::vector<uint8_t> header;  // the first bytes are enough for two ue(v) fields
    int zeros = 0;
    for (size_t i = 1; i < length && header.size() < 16; ++i) {
        if (zeros >= 2 && nal[i] == 3) {
            zeros = 0;
            continue;
        }
        header.push_back(nal[i]);
        zeros = nal[i] == 0 ? zeros + 1 : 0;
    }
    BitReader br(header);
    const uint32_t firstMb = br.ue();
    const uint32_t sliceType = br.ue();
    if (!br.ok() || firstMb != 0) {
        return -1;
    }
    return static_cast<int>(sliceType % 5);
}

}  // namespace streaminfo

#endif
