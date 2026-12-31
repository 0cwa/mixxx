#include <gtest/gtest.h>

#include "proto/musicaltimeline.pb.h"
#include "track/musicaltimeline.h"

namespace mixxx {
namespace {

using Timeline = MusicalTimeline;
using Kind = Timeline::Kind;
using Source = Timeline::Source;

Timeline::Identity identity() {
    return {TrackId(QVariant(3)),
            "audio-hash",
            audio::SampleRate(48000),
            audio::FramePos(9000),
            "grid-a",
            1};
}

Timeline::Point point(double frame, Kind kind, Source source, const QString& role = {}) {
    return {QUuid::createUuid(), audio::FramePos(frame), kind, source, role};
}

TEST(MusicalTimelineTest, EditRetainsIdentityAndRejectsStaleRevision) {
    auto before = Timeline::create(identity());
    ASSERT_TRUE(before);
    auto edge = point(200, Kind::SectionEdge, Source::Manual, "verse");
    auto first = before->edit(0, edge);
    ASSERT_TRUE(first);
    edge.frame = audio::FramePos(230.25);
    EXPECT_FALSE(first->edit(0, edge));
    auto second = first->edit(1, edge);
    ASSERT_TRUE(second);
    EXPECT_TRUE(before->points().empty());
    EXPECT_EQ(first->points().front().frame.value(), 200);
    ASSERT_EQ(second->points().size(), 1);
    EXPECT_EQ(second->points().front(), edge);
}

TEST(MusicalTimelineTest, DismissalSurvivesRescanAndDistinguishesIntent) {
    auto start = Timeline::create(identity())->beginAnalysis(1);
    auto proposed = point(300, Kind::PlayableCut, Source::Generated);
    auto populated = start->publish(start->job(), {proposed});
    ASSERT_TRUE(populated);
    auto dismissed = populated->dismiss(0,
            {proposed.id, proposed.kind, audio::FramePos(290), audio::FramePos(310)});
    ASSERT_TRUE(dismissed);
    auto rescan = dismissed->beginAnalysis(2);
    auto moved = point(304, Kind::PlayableCut, Source::Generated);
    auto edge = point(304, Kind::SectionEdge, Source::Generated, "verse");
    auto rescanResult = rescan->publish(rescan->job(), {moved, edge});
    ASSERT_TRUE(rescanResult);
    EXPECT_EQ(rescanResult->points(), (std::vector<Timeline::Point>{edge}));
    EXPECT_EQ(rescanResult->dismissals().size(), 1);
}

TEST(MusicalTimelineTest, KeepsProtectedAndSameRoleEdgesOnRescan) {
    const auto manual = point(100, Kind::SectionEdge, Source::Manual, "verse");
    const auto accepted = point(200, Kind::SectionEdge, Source::Accepted, "verse");
    const auto imported = point(300, Kind::PlayableCut, Source::Imported);
    auto start = Timeline::create(identity())
                         ->edit(0, manual)
                         ->edit(1, accepted)
                         ->edit(2, imported);
    ASSERT_TRUE(start);
    auto scanning = start->beginAnalysis(1);
    auto conflict = point(200, Kind::SectionEdge, Source::Generated, "chorus");
    auto result = scanning->publish(scanning->job(), {conflict});
    ASSERT_TRUE(result);
    EXPECT_EQ(result->points(), (std::vector<Timeline::Point>{manual, accepted, imported}));
    EXPECT_FALSE(result->publish(scanning->job(), {}));
    EXPECT_FALSE(result->edit(3, point(200, Kind::SectionEdge, Source::Imported)));
}

TEST(MusicalTimelineTest, RejectsStaleGenerationAndAudioIdentity) {
    auto start = Timeline::create(identity())->beginAnalysis(1);
    const auto old = start->job();
    auto manual = point(400, Kind::PlayableCut, Source::Manual);
    auto edited = start->edit(0, manual);
    ASSERT_TRUE(edited);
    EXPECT_FALSE(edited->publish(old, {}));
    auto rescan = edited->beginAnalysis(2);
    auto resnap = rescan->withGrid("grid-b", 2)->withGrid("grid-a", 3)->beginAnalysis(3);
    ASSERT_TRUE(resnap);
    EXPECT_FALSE(resnap->publish(rescan->job(), {}));
    EXPECT_EQ(resnap->points().front(), manual);
    auto different = resnap->job();
    different.identity.audioFingerprint = "different-audio";
    EXPECT_FALSE(resnap->publish(different, {}));
    EXPECT_TRUE(resnap->publish(resnap->job(), {}));
}

TEST(MusicalTimelineTest, RejectsInvalidInputAtomically) {
    auto start = Timeline::create(identity())->beginAnalysis(1);
    EXPECT_FALSE(start->edit(0, point(-1, Kind::PlayableCut, Source::Manual)));
    EXPECT_FALSE(start->edit(0, point(9000, Kind::SectionEdge, Source::Manual)));
    EXPECT_FALSE(start->edit(0, point(200, Kind::SectionEdge, Source::Generated)));
    auto good = point(100, Kind::PlayableCut, Source::Generated);
    auto bad = good;
    bad.frame = audio::FramePos();
    EXPECT_FALSE(start->publish(start->job(), {good, bad}));
    EXPECT_FALSE(start->publish(start->job(), {good, good}));
    EXPECT_TRUE(start->points().empty());
    EXPECT_TRUE(start->publish(start->job(), {good}));
}

TEST(MusicalTimelineTest, ProtobufPreservesDecisionsAcrossRestart) {
    auto manual = point(200.25, Kind::SectionEdge, Source::Manual, QString::fromUtf8("Couplet é"));
    auto rejected = point(300, Kind::PlayableCut, Source::Generated);
    auto transient = point(400, Kind::PlayableCut, Source::Generated);
    auto start = Timeline::create(identity())->edit(0, manual)->beginAnalysis(1);
    auto populated = start->publish(start->job(), {rejected, transient});
    ASSERT_TRUE(populated);
    auto dismissed = populated->dismiss(1,
            {rejected.id, rejected.kind, audio::FramePos(290), audio::FramePos(310)});
    ASSERT_TRUE(dismissed);
    const auto decoded = Timeline::deserialize(dismissed->serialize());
    ASSERT_TRUE(decoded.snapshot);
    EXPECT_EQ(decoded.error, Timeline::DecodeError::None);
    EXPECT_EQ(decoded.snapshot->editRevision(), 2);
    EXPECT_EQ(decoded.snapshot->identity().gridDigest, identity().gridDigest);
    EXPECT_EQ(decoded.snapshot->identity().gridGeneration, 0);
    EXPECT_EQ(decoded.snapshot->points(), (std::vector<Timeline::Point>{manual}));
    auto scan = decoded.snapshot->beginAnalysis(1);
    auto rescanned = scan->publish(scan->job(), {point(302, Kind::PlayableCut, Source::Generated)});
    ASSERT_TRUE(rescanned);
    EXPECT_EQ(rescanned->points(), (std::vector<Timeline::Point>{manual}));
}

TEST(MusicalTimelineTest, FutureAndMalformedDataAreDistinguishable) {
    proto::MusicalTimelineRecord future;
    future.set_format_version(99);
    const auto bytes = QByteArray::fromStdString(future.SerializeAsString());
    auto unknown = Timeline::deserialize(bytes);
    EXPECT_FALSE(unknown.snapshot);
    EXPECT_EQ(unknown.error, Timeline::DecodeError::UnsupportedVersion);
    EXPECT_EQ(Timeline::deserialize(QByteArray(2, char(0xff))).error,
            Timeline::DecodeError::Invalid);
    future.set_format_version(1);
    const auto missing = QByteArray::fromStdString(future.SerializeAsString());
    EXPECT_EQ(Timeline::deserialize(missing).error, Timeline::DecodeError::Invalid);
}

TEST(MusicalTimelineTest, UndoAndRedoKeepCurrentGridAndInvalidatePendingResults) {
    auto manual = point(200, Kind::PlayableCut, Source::Manual);
    auto before = Timeline::create(identity())->edit(0, manual)->beginAnalysis(1);
    auto withCandidate = before->publish(before->job(),
            {point(400, Kind::SectionEdge, Source::Generated)});
    ASSERT_TRUE(withCandidate);
    auto moved = manual;
    moved.frame = audio::FramePos(350);
    auto changed = withCandidate->edit(1, moved)->withGrid("grid-b", 2)->beginAnalysis(2);
    ASSERT_TRUE(changed);
    EXPECT_FALSE(changed->restoreEdits(1, *before));
    auto undone = changed->restoreEdits(2, *withCandidate);
    ASSERT_TRUE(undone);
    EXPECT_EQ(undone->editRevision(), 3);
    EXPECT_EQ(undone->identity().gridDigest, QByteArray("grid-b"));
    EXPECT_EQ(undone->points(), (std::vector<Timeline::Point>{manual}));
    EXPECT_FALSE(undone->publish(changed->job(), {}));

    auto redone = undone->restoreEdits(3, *changed);
    ASSERT_TRUE(redone);
    EXPECT_EQ(redone->editRevision(), 4);
    EXPECT_EQ(redone->points(), (std::vector<Timeline::Point>{moved}));
    const auto decoded = Timeline::deserialize(redone->serialize());
    ASSERT_TRUE(decoded.snapshot);
    EXPECT_EQ(decoded.snapshot->editRevision(), 4);
    EXPECT_EQ(decoded.snapshot->points(), redone->points());
}

TEST(MusicalTimelineTest, UndoRejectsAudioReplacement) {
    auto replacement = identity();
    replacement.audioFingerprint = "different-audio";
    auto original = Timeline::create(identity());
    auto edited =
            Timeline::create(replacement)
                    ->edit(0, point(20, Kind::SectionEdge, Source::Manual));
    ASSERT_TRUE(edited);
    EXPECT_FALSE(edited->restoreEdits(1, *original));
}

TEST(MusicalTimelineTest, ReopenAndParallelRequestsRejectReusedGeneration) {
    auto root = Timeline::deserialize(Timeline::create(identity())->serialize()).snapshot;
    ASSERT_TRUE(root);
    const auto old = root->beginAnalysis(1)->job();
    const auto other = root->beginAnalysis(1);
    const auto reopened = Timeline::deserialize(root->serialize()).snapshot->beginAnalysis(1);
    auto proposal = point(200, Kind::PlayableCut, Source::Generated);
    EXPECT_FALSE(other->publish(old, {proposal}));
    EXPECT_FALSE(reopened->publish(old, {proposal}));
    auto valid = reopened->publish(reopened->job(), {proposal});
    ASSERT_TRUE(valid);
    EXPECT_EQ(valid->points(), (std::vector<Timeline::Point>{proposal}));
    EXPECT_FALSE(valid->publish(reopened->job(), {}));
}

TEST(MusicalTimelineTest, ImportCannotRestoreADismissedIntent) {
    auto cut = point(100, Kind::PlayableCut, Source::Imported);
    auto deleted = Timeline::create(identity())
                           ->edit(0, cut)
                           ->dismiss(1,
                                   {cut.id,
                                           cut.kind,
                                           audio::FramePos(99),
                                           audio::FramePos(101)});
    ASSERT_TRUE(deleted);
    EXPECT_FALSE(deleted->edit(2, cut));
    EXPECT_FALSE(deleted->edit(2, point(99, cut.kind, Source::Imported)));
    EXPECT_TRUE(deleted->edit(2, point(101, cut.kind, Source::Imported)));
    EXPECT_TRUE(deleted->edit(2, point(100, Kind::SectionEdge, Source::Imported)));
    auto edge = cut;
    edge.kind = Kind::SectionEdge;
    edge.source = Source::Manual;
    EXPECT_FALSE(deleted->edit(2, edge));
    edge.source = Source::Generated;
    const auto job = deleted->beginAnalysis(1);
    const auto rescanned = job->publish(job->job(), {edge});
    ASSERT_TRUE(rescanned);
    EXPECT_TRUE(rescanned->points().empty());
    EXPECT_EQ(rescanned->dismissals().size(), 1);
    cut.source = Source::Manual;
    auto restored = rescanned->edit(2, cut);
    ASSERT_TRUE(restored);
    EXPECT_TRUE(restored->dismissals().empty());
    EXPECT_EQ(restored->points(), (std::vector<Timeline::Point>{cut}));
}

using Section = Timeline::MeterSection;
using Bar = Timeline::Bar;
using Frame = audio::FramePos;

TEST(MusicalTimelineTest, PickupShortBarAndLocalResetUseActualPulseFrames) {
    auto root = Timeline::create(identity());
    std::vector<Frame> pulses;
    for (double frame : {0,
                 100,
                 230,
                 400,
                 610,
                 700,
                 810,
                 1000,
                 1200,
                 1430,
                 1900,
                 3000,
                 3100,
                 3260,
                 3560,
                 4000,
                 5000,
                 6100,
                 7600,
                 8900}) {
        pulses.emplace_back(frame);
    }
    const Section main{Frame(230), 4, 4, {1, 1, 1, 1}};
    const Section shorten{Frame(810), 4, 4, {1, 1, 1, 1}, 2};
    const Section reset{Frame(3560), 3, 8, {2, 2, 3}, 0, true};
    auto manual = root->setMeter(0, {main, shorten, reset});
    ASSERT_TRUE(manual);
    EXPECT_EQ(manual->bars(pulses),
            (std::vector<Bar>{{Frame(0), Frame(230), 0, Bar::Kind::Pickup},
                    {Frame(230), Frame(810), 1, Bar::Kind::Full},
                    {Frame(810), Frame(1200), 2, Bar::Kind::Exceptional},
                    {Frame(1200), Frame(3100), 3, Bar::Kind::Full},
                    {Frame(3100), Frame(3560), 4, Bar::Kind::Partial},
                    {Frame(3560), Frame(6100), 1, Bar::Kind::Full},
                    {Frame(6100), Frame(9000), 2, Bar::Kind::Partial}}));
    auto decoded = Timeline::deserialize(manual->serialize());
    ASSERT_TRUE(decoded.snapshot);
    EXPECT_EQ(decoded.snapshot->meter(), manual->meter());
    EXPECT_EQ(decoded.snapshot->bars(pulses), manual->bars(pulses));
}

TEST(MusicalTimelineTest, UnknownMeterAndUnknownPhaseDoNotImplyFourFour) {
    auto root = Timeline::create(identity());
    const std::vector<Frame> pulses{Frame(0), Frame(100), Frame(200), Frame(300)};
    EXPECT_TRUE(root->bars(pulses).empty());
    const Section sixEight{std::nullopt, 2, 8, {3, 3}};
    auto noPhase = root->setMeter(0, {sixEight});
    ASSERT_TRUE(noPhase);
    EXPECT_TRUE(noPhase->bars(pulses).empty());
    auto roundTrip = Timeline::deserialize(noPhase->serialize());
    ASSERT_TRUE(roundTrip.snapshot);
    EXPECT_EQ(roundTrip.snapshot->meter(), noPhase->meter());
    const Section noMeter{Frame(0), 0, 0, {}};
    auto noCount = noPhase->setMeter(1, {noMeter});
    ASSERT_TRUE(noCount);
    EXPECT_EQ(noCount->bars(pulses),
            (std::vector<Bar>{{Frame(0), Frame(9000), 0, Bar::Kind::Unknown}}));
    auto counted = noCount->setMeter(2, {{Frame(0), 2, 0, {}}});
    ASSERT_TRUE(counted);
    EXPECT_EQ(counted->meter().front().denominator, 0u);
    EXPECT_TRUE(counted->meter().front().groups.empty());
    EXPECT_EQ(counted->bars(pulses).front().end, Frame(200));
}

TEST(MusicalTimelineTest, GridChangeRetainsTheOriginAndAbstainsWhenItNoLongerFits) {
    auto root = Timeline::create(identity())->beginAnalysis(1);
    auto manual = root->setMeter(0, {{Frame(100.5), 2, 8, {3, 3}}});
    ASSERT_TRUE(manual);
    EXPECT_FALSE(manual->publish(root->job(), {}));
    auto changed = manual->withGrid("grid-b", 2);
    ASSERT_TRUE(changed);
    EXPECT_EQ(changed->meter(), manual->meter());
    std::vector<Frame> shifted{Frame(0), Frame(101), Frame(210), Frame(330)};
    EXPECT_EQ(changed->bars(shifted),
            (std::vector<Bar>{{Frame(0), Frame(100.5), 0, Bar::Kind::Pickup},
                    {Frame(100.5), Frame(9000), 0, Bar::Kind::Unknown}}));
    EXPECT_EQ(changed->bars({}).back().kind, Bar::Kind::Unknown);
    auto cleared = changed->setMeter(1, {});
    ASSERT_TRUE(cleared);
    auto restored = cleared->restoreEdits(2, *manual);
    ASSERT_TRUE(restored);
    EXPECT_EQ(restored->meter(), manual->meter());
    EXPECT_EQ(restored->identity(), changed->identity());
    EXPECT_EQ(restored->editRevision(), 3u);
}

TEST(MusicalTimelineTest, InvalidMeterIsRejectedAtomicallyAndOnDecode) {
    auto root = Timeline::create(identity());
    const Section good{Frame(0), 2, 8, {3, 3}};
    for (const Section& bad : std::vector<Section>{{Frame(-1), 2, 0, {}},
                 {Frame(9000), 2, 0, {}},
                 {Frame(), 2, 0, {}},
                 {Frame(0), 2, 3, {1, 1}},
                 {Frame(0), 2, 4, {1}},
                 {Frame(0), 2, 4, {1, 0}},
                 {Frame(0), 2, 0, {1, 1}},
                 {Frame(0), 1, 0, {}, 65},
                 {Frame(0), 0, 0, {}, 2},
                 {Frame(0), 65, 0, {}},
                 {Frame(0), 2, 4, {64, UINT32_MAX}},
                 {std::nullopt, 0, 0, {}},
                 {std::nullopt, 4, 0, {}, 2}}) {
        EXPECT_FALSE(root->setMeter(0, {bad}));
    }
    EXPECT_FALSE(root->setMeter(1, {good}));
    EXPECT_FALSE(root->setMeter(0, {good, good}));
    EXPECT_FALSE(root->setMeter(0, {good, {std::nullopt, 2, 0, {}}}));
    EXPECT_EQ(root->editRevision(), 0u);
    auto manual = root->setMeter(0, {good});
    ASSERT_TRUE(manual);
    EXPECT_FALSE(manual->setMeter(1, {good}));
    for (const auto& invalid :
            std::vector<std::vector<Frame>>{{Frame(0), Frame(0)},
                    {Frame(10), Frame(5)},
                    {Frame()},
                    {Frame(-1)},
                    {Frame(9001)}}) {
        EXPECT_TRUE(manual->bars(invalid).empty());
    }
    proto::MusicalTimelineRecord record;
    ASSERT_TRUE(record.ParseFromString(manual->serialize().toStdString()));
    EXPECT_EQ(record.format_version(), 2u);
    record.set_format_version(1);
    EXPECT_EQ(Timeline::deserialize(QByteArray::fromStdString(record.SerializeAsString())).error,
            Timeline::DecodeError::Invalid);
    record.set_format_version(2);
    record.mutable_meter(0)->set_pulses(9);
    EXPECT_EQ(Timeline::deserialize(QByteArray::fromStdString(record.SerializeAsString())).error,
            Timeline::DecodeError::Invalid);
}

TEST(MusicalTimelineTest, ExhaustiveShortPulseSequencesHaveContiguousHalfOpenBars) {
    const auto root = Timeline::create(identity());
    for (uint32_t count = 2; count <= 32; ++count) {
        std::vector<Frame> pulses;
        for (uint32_t i = 0; i < count; ++i) {
            pulses.emplace_back(i * i + 0.125);
        }
        pulses.emplace_back(9000);
        for (uint32_t origin = 0; origin < count; ++origin) {
            for (uint32_t meter = 1; meter <= 12; ++meter) {
                auto timeline = root->setMeter(0, {{pulses[origin], meter, 0, {}}});
                ASSERT_TRUE(timeline);
                const auto spans = timeline->bars(pulses);
                ASSERT_EQ(spans.size(), 1u + (count - origin + meter - 1) / meter);
                EXPECT_EQ(spans.front().kind, Bar::Kind::Pickup);
                EXPECT_EQ(spans.front().start, Frame(0));
                EXPECT_EQ(spans.back().end, timeline->identity().end);
                for (uint32_t i = origin; i < count; ++i) {
                    const auto n = (i - origin) / meter + 1;
                    EXPECT_EQ(spans[n].number, n);
                    EXPECT_EQ(spans[n - 1].end, spans[n].start);
                    EXPECT_LE(spans[n].start, pulses[i]);
                    EXPECT_LT(pulses[i], spans[n].end);
                }
            }
        }
    }
}

} // namespace
} // namespace mixxx
