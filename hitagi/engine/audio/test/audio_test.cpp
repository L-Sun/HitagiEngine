#include "test_macros.hpp"

import std;
import interop.gtest;
import core;
import engine;
import audio;

namespace hitagi::audio::test {

TEST(AudioTest, HeadlessPushPullAndBufferedMs) {
    AudioDevice device({.headless = true, .master_gain = 0.5f});
    ASSERT_TRUE(device.IsReady());
    ASSERT_TRUE(device.IsHeadless());

    auto stream = device.CreateStream({.sample_rate = 44100, .channels = 1, .gain = 1.0f});
    ASSERT_NE(stream, nullptr);
    EXPECT_TRUE(stream->IsActive());

    std::vector<float> input(4410, 0.8f);  // 100 ms @ 44.1 kHz mono
    stream->PushPcm(input);
    EXPECT_NEAR(stream->BufferedMs(), 100.0, 0.5);

    std::vector<float> output(4410, 0.0f);
    EXPECT_EQ(stream->PullSamples(output), 4410u);
    for (float s : output) {
        EXPECT_NEAR(s, 0.4f, 1e-4f);  // 0.8 * master_gain(0.5)
    }
    EXPECT_NEAR(stream->BufferedMs(), 0.0, 0.01);
}

TEST(AudioTest, FlushFadeOutDropsOldSamplesAndPreservesNewAudio) {
    AudioDevice device({.headless = true, .master_gain = 1.0f});
    auto        stream = device.CreateStream({.sample_rate = 1000, .channels = 1, .gain = 1.0f});

    // Queue 50 ms of +0.8 (old utterance), pull 5 ms so m_LastFrame is warm.
    std::vector<float> old_audio(50, 0.8f);
    stream->PushPcm(old_audio);
    std::vector<float> warm(5, 0.0f);
    stream->PullSamples(warm);
    EXPECT_NEAR(warm.back(), 0.8f, 1e-4f);

    // Trigger 10 ms barge-in flush, then immediately enqueue 20 ms of -0.5 (new utterance).
    stream->Flush(10.0);
    std::vector<float> new_audio(20, -0.5f);
    stream->PushPcm(new_audio);

    // Pull 10 ms fade + 20 ms new audio = 30 samples.
    std::vector<float> pulled(30, 0.0f);
    stream->PullSamples(pulled);

    // First 10 samples ramp smoothly downward from 0.8 toward 0.
    EXPECT_NEAR(pulled[0], 0.8f, 1e-4f);
    EXPECT_LT(pulled[9], 0.15f);
    EXPECT_GT(pulled[9], 0.0f);
    // Remaining 20 samples are the newly pushed utterance, NOT the flushed old utterance.
    for (std::size_t i = 10; i < 30; ++i) {
        EXPECT_NEAR(pulled[i], -0.5f, 1e-4f);
    }
}

TEST(AudioTest, AudioPluginRegistersDeviceResource) {
    core::Runtime runtime;
    App           app(runtime, "AudioPluginTest");
    app.AddPlugin(AudioPlugin{.config = {.headless = true, .master_gain = 0.75f}});
    ASSERT_TRUE(app.GetWorld().HasResource<AudioDevice>());
    auto& dev = app.GetWorld().GetResource<AudioDevice>();
    EXPECT_TRUE(dev.IsReady());
    EXPECT_NEAR(dev.MasterGain(), 0.75f, 1e-5f);
}

}  // namespace hitagi::audio::test
