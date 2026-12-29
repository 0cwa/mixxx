#include <gtest/gtest.h>

#include "test/mixxxtest.h"
#include "track/track.h"
#include "waveform/renderers/allshader/waveformrendererrgb.h"
#include "waveform/renderers/waveformwidgetrenderer.h"

TEST_F(MixxxTest, DeferNewWaveformUntilItsScaleIsReady) {
    auto pTrack = Track::newTemporary();
    pTrack->setAudioProperties(mixxx::audio::ChannelCount(2),
            mixxx::audio::SampleRate(48000),
            mixxx::audio::Bitrate(),
            mixxx::Duration::fromMillis(1000));
    WaveformWidgetRenderer renderer;
    renderer.resizeRenderer(256, 64, 1.0);
    renderer.setTrack(pTrack);
    allshader::WaveformRendererRGB rgb(&renderer);

    // Analysis publishes the waveform after the display range was computed.
    renderer.onPreRender();
    pTrack->setWaveform(WaveformPointer::create(48000, 48000, 441, -1, 0));
    rgb.preprocess();
    EXPECT_EQ(0, rgb.geometry().vertexCount());

    renderer.onPreRender();
    rgb.preprocess();
    EXPECT_GT(rgb.geometry().vertexCount(), 0);
    EXPECT_DOUBLE_EQ(renderer.getVisualSamplePerPixel() * 48000.0 / 441,
            renderer.getAudioSamplePerPixel());

    pTrack->setWaveform({});
    rgb.preprocess();
    EXPECT_EQ(0, rgb.geometry().vertexCount());
}
