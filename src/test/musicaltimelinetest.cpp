#include <gtest/gtest.h>

#include "proto/musicaltimeline.pb.h"
#include "track/musicaltimeline.h"

namespace mixxx {
namespace {

using Timeline = MusicalTimeline;
using Kind = Timeline::Kind;
using Source = Timeline::Source;

Timeline::Identity identity() {
    return {TrackId(QVariant(3)), "audio-hash", audio::SampleRate(48000),
            audio::FramePos(9000), "grid-a", 1};
}

Timeline::Point point(double frame, Kind kind, Source source, QString role = {}) {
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
    auto start = Timeline::create(identity())->edit(0, manual)->edit(1, accepted)->edit(2, imported);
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
    future.set_format_version(2);
    const auto bytes = QByteArray::fromStdString(future.SerializeAsString());
    auto unknown = Timeline::deserialize(bytes);
    EXPECT_FALSE(unknown.snapshot);
    EXPECT_EQ(unknown.error, Timeline::DecodeError::UnsupportedVersion);
    EXPECT_EQ(Timeline::deserialize(QByteArray(2, char(0xff))).error, Timeline::DecodeError::Invalid);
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
    auto edited = Timeline::create(replacement)->edit(0, point(20, Kind::SectionEdge, Source::Manual));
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
    auto deleted = Timeline::create(identity())->edit(0, cut)->dismiss(1,
            {cut.id, cut.kind, audio::FramePos(99), audio::FramePos(101)});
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

} // namespace
} // namespace mixxx
