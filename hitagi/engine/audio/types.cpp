export module audio:types;

import std;

export namespace hitagi::audio {

struct AudioSpec {
    std::uint32_t sample_rate = 48000;
    std::uint16_t channels    = 2;
};

struct AudioDeviceConfig {
    AudioSpec output_spec{};
    bool      headless    = false;
    float     master_gain = 1.0f;
};

struct AudioStreamDesc {
    std::uint32_t sample_rate        = 44100;
    std::uint16_t channels           = 1;
    float         gain               = 1.0f;
    std::size_t   ring_capacity_pow2 = std::size_t{1} << 19;  // Must be power of 2; ~11.8s @ 44.1 kHz mono.
};

}  // namespace hitagi::audio
