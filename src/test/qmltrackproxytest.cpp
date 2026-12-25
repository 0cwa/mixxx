#include <gtest/gtest.h>

#include <memory>

#include "qml/qmlcueproxy.h"
#include "qml/qmltrackproxy.h"
#include "test/mixxxtest.h"
#include "track/track.h"

using namespace mixxx::qml;

namespace {

class QmlTrackProxyTest : public MixxxTest {
  protected:
    CuePointer addCue(mixxx::CueType type,
            int hotcue,
            double start,
            mixxx::audio::FramePos end = mixxx::audio::kInvalidFramePos) {
        return m_pTrack->createAndAddCue(
                type, hotcue, mixxx::audio::FramePos(start), end);
    }

    static QVariant value(QmlCuesModel* pModel, int row, const char* role) {
        return pModel->get(row).toMap().value(role);
    }

    TrackPointer m_pTrack = Track::newTemporary();
};

TEST_F(QmlTrackProxyTest, MemoryCuesAreSeparateFromHotcues) {
    addCue(mixxx::CueType::HotCue, 0, 100);
    addCue(mixxx::CueType::Memory, Cue::kNoHotCue, 200);
    QmlTrackProxy proxy(m_pTrack);
    addCue(mixxx::CueType::Memory, Cue::kNoHotCue, 300, mixxx::audio::FramePos(400))
            ->setActiveLoop(true);

    EXPECT_EQ(1, proxy.getCuesModel()->rowCount({}));
    auto* pModel = proxy.getMemoryCuesModel();
    ASSERT_EQ(2, pModel->rowCount({}));
    EXPECT_EQ(200, value(pModel, 0, "startPosition").toDouble());
    EXPECT_FALSE(value(pModel, 0, "isLoop").toBool());
    EXPECT_FALSE(value(pModel, 0, "isActiveLoop").toBool());
    EXPECT_EQ(300, value(pModel, 1, "startPosition").toDouble());
    EXPECT_TRUE(value(pModel, 1, "isLoop").toBool());
    EXPECT_TRUE(value(pModel, 1, "isActiveLoop").toBool());
}

TEST_F(QmlTrackProxyTest, EditMemoryCue) {
    const auto pCue = addCue(mixxx::CueType::Memory,
            Cue::kNoHotCue,
            200,
            mixxx::audio::FramePos(400));
    QmlTrackProxy proxy(m_pTrack);
    EXPECT_EQ(nullptr, proxy.getMemoryCue(1));
    const std::unique_ptr<QmlCueProxy> pCueProxy(proxy.getMemoryCue(0));
    ASSERT_TRUE(pCueProxy);
    EXPECT_TRUE(pCueProxy->isMemoryCue());
    EXPECT_TRUE(pCueProxy->isLoop());

    pCueProxy->setLabel(QStringLiteral("Drums"));
    pCueProxy->setColor(QColor(1, 2, 3));
    pCueProxy->setActiveLoop(true);
    EXPECT_EQ(QStringLiteral("Drums"), pCue->getLabel());
    EXPECT_EQ(mixxx::RgbColor(0x010203), pCue->getColor());
    EXPECT_TRUE(pCue->isActiveLoop());

    // A memory loop becomes a saved loop
    EXPECT_TRUE(pCueProxy->copy());
    const std::unique_ptr<QmlCueProxy> pHotcueProxy(proxy.getHotcue(1));
    ASSERT_TRUE(pHotcueProxy);
    EXPECT_FALSE(pHotcueProxy->isMemoryCue());
    EXPECT_TRUE(pHotcueProxy->isActiveLoop());
    EXPECT_EQ(QStringLiteral("Drums"), pHotcueProxy->getLabel());

    pCueProxy->remove();
    EXPECT_EQ(0, proxy.getMemoryCuesModel()->rowCount({}));
    EXPECT_TRUE(pHotcueProxy->copy());
    EXPECT_EQ(1, proxy.getMemoryCuesModel()->rowCount({}));
}

TEST_F(QmlTrackProxyTest, UnusedEndPositionIsNoLoop) {
    // The menu for hotcues keeps the end position while the type is changed
    addCue(mixxx::CueType::HotCue, 0, 200, mixxx::audio::FramePos(400));
    addCue(mixxx::CueType::Jump, 1, 200, mixxx::audio::FramePos(400));
    QmlTrackProxy proxy(m_pTrack);
    const std::unique_ptr<QmlCueProxy> pHotcue(proxy.getHotcue(1));
    ASSERT_TRUE(pHotcue);
    EXPECT_FALSE(pHotcue->isLoop());
    EXPECT_EQ(-1.0, pHotcue->getEndSeconds());
    const std::unique_ptr<QmlCueProxy> pJump(proxy.getHotcue(2));
    ASSERT_TRUE(pJump);
    EXPECT_FALSE(pJump->copy());
    EXPECT_EQ(nullptr, proxy.getHotcue(0));
    EXPECT_EQ(nullptr, proxy.getHotcue(3));
}

} // namespace
