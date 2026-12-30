// A small adaptive binary range coder (the scheme LZMA uses), for packing solve files.
//
// Every bit is coded against a 12-bit probability that moves towards what it has just seen, so
// the coder learns the data as it goes and nothing but the bits themselves is stored.  A byte is
// coded as eight bits walking down a 256-entry tree of such probabilities.  The encoder and the
// decoder expose the same two calls, bit() and byte(), so one templated routine can describe a
// file layout once and be run in either direction (see codeRows in solver.cpp).
#pragma once
#include <cstddef>
#include <cstdint>
#include <vector>

namespace sg {

static const int RC_PROB_BITS = 11;
static const uint16_t RC_PROB_INIT = 1 << (RC_PROB_BITS - 1);  // "0 and 1 equally likely"
static const int RC_ADAPT = 4;                                 // higher = slower to change its mind

class RangeEncoder {
public:
    std::vector<uint8_t> out;
    // Codes `b` (0 or 1) against probability `p`, updates `p`, returns `b`.
    inline int bit(uint16_t& p, int b) {
        const uint32_t bound = (range_ >> RC_PROB_BITS) * p;
        if (!b) {
            range_ = bound;
            p = (uint16_t)(p + (((1 << RC_PROB_BITS) - p) >> RC_ADAPT));
        } else {
            low_ += bound;
            range_ -= bound;
            p = (uint16_t)(p - (p >> RC_ADAPT));
        }
        while (range_ < (1u << 24)) { range_ <<= 8; shiftLow(); }
        return b;
    }
    // Codes the byte `v` against a 256-entry probability tree, returns `v`.
    inline int byte(uint16_t* tree, int v) {
        int m = 1;
        for (int i = 7; i >= 0; i--) m = (m << 1) | bit(tree[m], (v >> i) & 1);
        return v;
    }
    // Call once after the last symbol; `out` is then complete.
    void finish() { for (int i = 0; i < 5; i++) shiftLow(); }

private:
    uint64_t low_ = 0;
    uint32_t range_ = 0xFFFFFFFFu;
    uint8_t cache_ = 0;
    uint64_t pending_ = 1;
    void shiftLow() {
        if ((uint32_t)low_ < 0xFF000000u || (low_ >> 32) != 0) {
            const uint8_t carry = (uint8_t)(low_ >> 32);
            uint8_t b = cache_;
            do { out.push_back((uint8_t)(b + carry)); b = 0xFF; } while (--pending_);
            cache_ = (uint8_t)(low_ >> 24);
        }
        pending_++;
        low_ = (low_ & 0x00FFFFFFu) << 8;
    }
};

class RangeDecoder {
public:
    RangeDecoder(const uint8_t* data, size_t n) : in_(data), n_(n) {
        for (int i = 0; i < 5; i++) code_ = (code_ << 8) | next();
    }
    // The value argument is ignored; it is there so the encoder and decoder have the same calls.
    inline int bit(uint16_t& p, int = 0) {
        const uint32_t bound = (range_ >> RC_PROB_BITS) * p;
        int b;
        if (code_ < bound) {
            range_ = bound;
            p = (uint16_t)(p + (((1 << RC_PROB_BITS) - p) >> RC_ADAPT));
            b = 0;
        } else {
            code_ -= bound;
            range_ -= bound;
            p = (uint16_t)(p - (p >> RC_ADAPT));
            b = 1;
        }
        while (range_ < (1u << 24)) { range_ <<= 8; code_ = (code_ << 8) | next(); }
        return b;
    }
    inline int byte(uint16_t* tree, int = 0) {
        int m = 1;
        for (int i = 0; i < 8; i++) m = (m << 1) | bit(tree[m]);
        return m & 0xFF;
    }
    // True when the decoder wanted more bytes than it was given: the input is cut short or corrupt.
    bool overrun() const { return overrun_; }
    // True when every input byte has been read (a complete stream ends exactly here).
    bool atEnd() const { return pos_ == n_; }

private:
    const uint8_t* in_;
    size_t n_, pos_ = 0;
    uint32_t code_ = 0, range_ = 0xFFFFFFFFu;
    bool overrun_ = false;
    inline uint32_t next() {
        if (pos_ < n_) return in_[pos_++];
        overrun_ = true;
        return 0;
    }
};

}  // namespace sg
