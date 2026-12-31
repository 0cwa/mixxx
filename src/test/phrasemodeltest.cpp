#include <gtest/gtest.h>

#include <QFile>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <numbers>

#include "analyzer/phrasemodel.h"
#include "util/fpclassify.h"

namespace {
using mixxx::PhraseFeatures;
using mixxx::PhraseModel;

TEST(PhraseModelTest, StreamBoundariesAndChannelPolarityPreserveFeatures) {
    constexpr int kRate = 22050;
    std::vector<float> mono(4 * kRate);
    std::vector<float> stereo;
    for (size_t i = 0; i < mono.size(); ++i) {
        mono[i] = static_cast<float>(0.4 *
                std::sin(i * (i < 2 * kRate ? 86 : 950) * 2 * std::numbers::pi /
                        kRate));
        stereo.push_back(mono[i]);
        stereo.push_back(-mono[i]);
    }
    PhraseFeatures full(kRate, 1);
    PhraseFeatures split(kRate, 2);
    ASSERT_TRUE(full.append(std::span(mono).first(2 * kRate)));
    ASSERT_TRUE(full.append(std::span(mono).last(2 * kRate)));
    for (size_t i = 0; i < stereo.size(); i += 622) {
        ASSERT_TRUE(split.append(std::span(stereo).subspan(
                i, std::min<size_t>(622, stereo.size() - i))));
    }
    std::vector<PhraseFeatures::Levels> levels;
    const auto a = full.finish(nullptr, &levels);
    ASSERT_EQ(levels.size(), a.size());
    ASSERT_EQ(levels.size(), 40);
    EXPECT_NEAR(levels[12].full, levels[25].full, 0.01);
    EXPECT_GT(levels[12].subBass, levels[25].subBass + 2.0);
    const auto b = split.finish();
    ASSERT_EQ(b.size(), a.size());
    EXPECT_GT(a[20][8], a[14][8] + 0.5f);
    for (size_t i = 0; i < a.size(); ++i) {
        for (size_t j = 0; j < a[i].size(); ++j) {
            EXPECT_NEAR(a[i][j], b[i][j], 0.0001f);
        }
    }
}

TEST(PhraseModelTest, InvalidOrCancelledAnalysisCannotYieldPartialPredictions) {
    std::vector<float> samples(44100);
    PhraseFeatures incomplete(44100, 2);
    EXPECT_FALSE(incomplete.append(std::span(samples).subspan(1)));
    EXPECT_TRUE(incomplete.finish().empty());
    PhraseFeatures broken(44100, 1);
    ASSERT_TRUE(broken.append(samples));
    samples[1] = util_float_nan();
    EXPECT_FALSE(broken.append(samples));
    EXPECT_TRUE(broken.finish().empty());
    PhraseFeatures cancelled(44100, 1);
    samples[1] = 0;
    ASSERT_TRUE(cancelled.append(samples));
    std::atomic_bool stop{true};
    EXPECT_TRUE(cancelled.finish(&stop).empty());
    const PhraseModel missing({});
    EXPECT_FALSE(missing.valid());
    std::vector<PhraseFeatures::Frame> inputs(32);
    EXPECT_TRUE(missing.predict(inputs).empty());
    EXPECT_TRUE(PhraseModel::embedded().predict(inputs, &stop).empty());
    inputs.back()[5] = util_float_infinity();
    EXPECT_TRUE(PhraseModel::embedded().predict(inputs).empty());
}

TEST(PhraseModelTest, BundledModelChecksFormatAndUsesBothSidesOfEachMoment) {
    const auto& model = PhraseModel::embedded();
#ifdef EMBED_PHRASE_MODEL
    ASSERT_TRUE(model.valid());
    QFile file(QStringLiteral(":/models/phrase-v1.bin"));
    ASSERT_TRUE(file.open(QIODevice::ReadOnly));
    auto data = file.readAll();
    const auto bytes = std::span(reinterpret_cast<unsigned char*>(data.data()),
            static_cast<size_t>(data.size()));
    ASSERT_EQ(bytes.size(), 85492);
    EXPECT_FALSE(PhraseModel(bytes.first(bytes.size() - 1)).valid());
    bytes[0] ^= 1;
    EXPECT_FALSE(PhraseModel(bytes).valid());
    bytes[0] ^= 1;
    std::fill_n(bytes.begin() + 16, 4, 0xff);
    EXPECT_FALSE(PhraseModel(bytes).valid());
    std::vector<PhraseFeatures::Frame> inputs(160);
    const auto initial = model.predict(inputs);
    ASSERT_EQ(initial.size(), inputs.size());
    inputs[80].fill(0.5f);
    const auto changed = model.predict(inputs);
    ASSERT_EQ(changed.size(), inputs.size());
    constexpr PhraseModel::Output kReference{-11.481105f,
            -8.276179f,
            2.437791f,
            -2.094121f,
            -2.281091f,
            -1.715455f,
            3.928622f,
            -1.883350f,
            -2.357121f,
            0.245862f};
    for (size_t i = 0; i < kReference.size(); ++i) {
        EXPECT_NEAR(changed[80][i], kReference[i], 0.0001f);
    }
    EXPECT_EQ(initial[0], changed[0]);
    EXPECT_NE(initial[79], changed[79]);
    EXPECT_NE(initial[81], changed[81]);
    EXPECT_EQ(initial.back(), changed.back());
#else
    EXPECT_FALSE(model.valid());
#endif
}
} // namespace
