#pragma once

#include <QDialog>
#include <QPointer>
#include <optional>

#include "library/timelinereader.h"
#include "track/track_decl.h"
#include "waveform/timelinelayout.h"

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QSpinBox;
class QTreeWidget;
class QTreeWidgetItem;
class TrackCollectionManager;
class WTimelineStrip;

class DlgMusicalTimeline final : public QDialog {
    Q_OBJECT
  public:
    DlgMusicalTimeline(TrackCollectionManager* manager,
            TrackPointer track,
            QWidget* parent = nullptr);
    static void showFor(TrackCollectionManager* manager,
            const TrackPointer& track,
            QWidget* parent,
            QWindow* transientParent = nullptr);

  protected:
    void reject() override;

  private:
    using Timeline = mixxx::MusicalTimeline;
    using Frame = mixxx::audio::FramePos;
    using Editor = mixxx::TimelineEditor;
    void read(bool saving);
    void clearSuggestions();
    bool suggestionsCurrent() const;
    void detect();
    void showSuggestions(mixxx::TimelineReader::Result result);
    void review(Editor::Decision decision);
    void usePattern();
    void status(const QString& text, bool error = false);
    void refresh();
    void updateActions();
    void selectPoint(const QUuid& id);
    void selectRow(QTreeWidgetItem* item);
    void cursor(Frame frame);
    void add(Timeline::Kind kind);
    void move(Frame frame, bool snap);
    void nudge(double amount);
    void remove();
    void setMeter();
    void removeMeter();
    void history(bool redo);
    void finishEdit(bool changed, const QString& error);
    Frame snapped(Frame value) const;
    QString timeText(Frame frame) const;
    QString barText(Frame frame) const;
    uint64_t revision() const;
    const Timeline::Point* selected() const;

    QPointer<TrackCollectionManager> m_manager;
    TrackPointer m_track;
    std::optional<Editor> m_editor;
    mixxx::BeatsPointer m_grid;
    mixxx::TimelineReader m_reader;
    Timeline::Snapshot m_original;
    mixxx::TimelineSource m_analysisSource;
    std::vector<Timeline::Point> m_proposals;
    std::optional<mixxx::PhraseMeter> m_pattern;
    bool m_analyzing{false};
    bool m_busy{false};
    QUuid m_selection;
    int m_meterIndex{-1};
    Frame m_cursor{0};
    QWidget* m_body;
    QLabel* m_status;
    QLabel* m_time;
    WTimelineStrip* m_strip;
    QTreeWidget* m_list;
    QDoubleSpinBox* m_frame;
    QComboBox* m_snap;
    QLineEdit* m_role;
    QComboBox* m_meter;
    QSpinBox* m_pulses;
    QSpinBox* m_first;
    QCheckBox* m_restart;
    QPushButton* m_detect;
    QPushButton* m_acceptSuggestion;
    QPushButton* m_dismissSuggestion;
    QPushButton* m_usePattern;
    QPushButton* m_move;
    QPushButton* m_earlier;
    QPushButton* m_later;
    QPushButton* m_remove;
    QPushButton* m_removeMeter;
    QPushButton* m_undo;
    QPushButton* m_redo;
    QPushButton* m_save;
    QPushButton* m_reload;
};
