#include "library/dlgmusicaltimeline.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QGridLayout>
#include <QGroupBox>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSlider>
#include <QSpinBox>
#include <QTreeWidget>
#include <QVBoxLayout>
#include <QWindow>
#include <algorithm>
#include <functional>
#include <utility>

#include "library/trackcollection.h"
#include "library/trackcollectionmanager.h"
#include "moc_dlgmusicaltimeline.cpp"
#include "track/track.h"
#include "widget/wtimelinestrip.h"

namespace {
constexpr int kFrame = Qt::UserRole;
constexpr int kId = Qt::UserRole + 1;
constexpr int kMeter = Qt::UserRole + 2;
enum Meter { Four,
    Three,
    Compound,
    Seven,
    Custom,
    UnknownMeter };

QPushButton* button(QWidget* parent, const QString& text, const char* name) {
    auto* result = new QPushButton(text, parent);
    result->setAutoDefault(false);
    result->setObjectName(name);
    return result;
}

void confirmEdit(QWidget* owner,
        const QString& title,
        const QString& question,
        QMessageBox::StandardButton confirm,
        QMessageBox::StandardButton cancel,
        std::function<void()> apply) {
    // Closing a Quick window may destroy the editor while this prompt is open.
    auto* box = new QMessageBox(QMessageBox::Question, title, question, confirm | cancel, owner);
    box->setAttribute(Qt::WA_DeleteOnClose);
    box->setDefaultButton(cancel);
    QObject::connect(box,
            &QDialog::finished,
            owner,
            [confirm, apply = std::move(apply)](int result) {
                if (result == confirm) {
                    apply();
                }
            });
    box->open();
}
} // namespace

void DlgMusicalTimeline::showFor(TrackCollectionManager* manager,
        const TrackPointer& track,
        QWidget* parent,
        QWindow* transientParent) {
    if (!manager || !track || !track->getId().isValid()) {
        return;
    }
    auto* dialog = new DlgMusicalTimeline(manager, track, parent);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    if (transientParent) {
        dialog->winId();
        dialog->windowHandle()->setTransientParent(transientParent);
        connect(transientParent, &QWindow::visibleChanged, dialog, [dialog](bool visible) {
            if (!visible) {
                dialog->close();
            }
        });
        connect(transientParent, &QObject::destroyed, dialog, &QWidget::close);
    }
    dialog->show();
}

DlgMusicalTimeline::DlgMusicalTimeline(
        TrackCollectionManager* manager, TrackPointer track, QWidget* parent)
        : QDialog(parent),
          m_manager(manager),
          m_track(std::move(track)) {
    setObjectName("musicalTimeline");
    setWindowTitle(tr("Prepare Timeline"));
    resize(960, 660);
    auto* layout = new QVBoxLayout(this);
    auto* title = new QLabel(this);
    title->setTextFormat(Qt::PlainText);
    title->setText(m_track ? m_track->getTitleInfo() : tr("Missing track"));
    title->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    auto font = title->font();
    font.setBold(true);
    title->setFont(font);
    layout->addWidget(title);

    m_body = new QWidget(this);
    auto* body = new QVBoxLayout(m_body);
    body->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(m_body, 1);
    m_strip = new WTimelineStrip(m_body);
    body->addWidget(m_strip, 1);
    m_strip->positionRequested = [this](Frame frame) { cursor(frame); };
    m_strip->pointSelected = [this](const QUuid& id) { selectPoint(id); };
    m_strip->moveRequested = [this](Frame frame) { move(frame, true); };
    m_strip->nudgeRequested = [this](double amount) { nudge(amount); };

    auto* position = new QHBoxLayout;
    body->addLayout(position);
    m_frame = new QDoubleSpinBox(m_body);
    m_frame->setObjectName("frame");
    m_frame->setDecimals(6);
    m_frame->setKeyboardTracking(false);
    m_frame->setMinimumWidth(163);
    auto* frameLabel = new QLabel(tr("&Frame"), m_body);
    frameLabel->setBuddy(m_frame);
    position->addWidget(frameLabel);
    position->addWidget(m_frame);
    connect(m_frame, &QDoubleSpinBox::valueChanged, this, [this](double value) {
        cursor(Frame(value));
    });
    m_time = new QLabel(m_body);
    m_time->setObjectName("cursorTime");
    position->addWidget(m_time, 1);
    m_snap = new QComboBox(m_body);
    m_snap->setObjectName("snap");
    m_snap->addItems({tr("Free"), tr("Beat"), tr("Bar")});
    auto* snapLabel = new QLabel(tr("&Snap"), m_body);
    snapLabel->setBuddy(m_snap);
    position->addWidget(snapLabel);
    position->addWidget(m_snap);
    auto* zoom = new QSlider(Qt::Horizontal, m_body);
    zoom->setObjectName("zoom");
    zoom->setRange(0, 7);
    zoom->setMaximumWidth(130);
    auto* zoomLabel = new QLabel(tr("&Zoom"), m_body);
    zoomLabel->setBuddy(zoom);
    position->addWidget(zoomLabel);
    position->addWidget(zoom);
    connect(zoom, &QSlider::valueChanged, m_strip, &WTimelineStrip::setZoom);
    m_strip->zoomRequested = [zoom](int value) { zoom->setValue(value); };

    auto* suggestions = new QHBoxLayout;
    body->addLayout(suggestions);
    m_acceptSuggestion = button(m_body, tr("&Accept suggestion"), "acceptSuggestion");
    m_dismissSuggestion = button(m_body, tr("D&ismiss suggestion"), "dismissSuggestion");
    m_usePattern = button(m_body, QString(), "usePattern");
    suggestions->addWidget(m_acceptSuggestion);
    suggestions->addWidget(m_dismissSuggestion);
    suggestions->addStretch();
    suggestions->addWidget(m_usePattern);
    connect(m_acceptSuggestion, &QPushButton::clicked, this, [this] {
        review(Editor::Decision::Accept);
    });
    connect(m_dismissSuggestion, &QPushButton::clicked, this, [this] {
        review(Editor::Decision::Dismiss);
    });
    connect(m_usePattern, &QPushButton::clicked, this, &DlgMusicalTimeline::usePattern);

    auto* main = new QHBoxLayout;
    body->addLayout(main, 2);
    m_list = new QTreeWidget(m_body);
    m_list->setObjectName("events");
    m_list->setAccessibleName(tr("Timeline events"));
    m_list->setRootIsDecorated(false);
    m_list->setAlternatingRowColors(true);
    m_list->setUniformRowHeights(true);
    m_list->setHeaderLabels({tr("Time"),
            tr("Bar"),
            tr("Event"),
            tr("Role or meter"),
            tr("Source")});
    m_list->header()->setStretchLastSection(false);
    m_list->header()->setSectionResizeMode(QHeaderView::ResizeToContents);
    m_list->header()->setSectionResizeMode(3, QHeaderView::Stretch);
    main->addWidget(m_list, 1);
    connect(m_list,
            &QTreeWidget::currentItemChanged,
            this,
            [this](QTreeWidgetItem* item) { selectRow(item); });

    auto* commands = new QVBoxLayout;
    main->addLayout(commands);
    auto* events = new QGroupBox(tr("Cuts and sections"), m_body);
    commands->addWidget(events);
    auto* eventGrid = new QGridLayout(events);
    m_role = new QLineEdit(events);
    m_role->setMaxLength(80);
    m_role->setObjectName("role");
    m_role->setPlaceholderText(tr("Section role (optional)"));
    m_role->setAccessibleName(tr("Section role"));
    eventGrid->addWidget(m_role, 0, 0, 1, 2);
    auto* split = button(events, tr("&Split section"), "split");
    auto* cut = button(events, tr("Add &cut"), "cut");
    eventGrid->addWidget(split, 1, 0);
    eventGrid->addWidget(cut, 1, 1);
    m_move = button(events, tr("Apply &edit"), "applyPoint");
    m_remove = button(events, tr("&Remove…"), "remove");
    eventGrid->addWidget(m_move, 2, 0);
    eventGrid->addWidget(m_remove, 2, 1);
    m_earlier = button(events, tr("−1 frame"), "earlier");
    m_later = button(events, tr("+1 frame"), "later");
    eventGrid->addWidget(m_earlier, 3, 0);
    eventGrid->addWidget(m_later, 3, 1);
    connect(split, &QPushButton::clicked, this, [this] { add(Timeline::Kind::SectionEdge); });
    connect(cut, &QPushButton::clicked, this, [this] { add(Timeline::Kind::PlayableCut); });
    connect(m_move, &QPushButton::clicked, this, [this] { move(m_cursor, true); });
    connect(m_remove, &QPushButton::clicked, this, &DlgMusicalTimeline::remove);
    connect(m_earlier, &QPushButton::clicked, this, [this] { nudge(-1); });
    connect(m_later, &QPushButton::clicked, this, [this] { nudge(1); });

    auto* meter = new QGroupBox(tr("Meter at cursor"), m_body);
    commands->addWidget(meter);
    auto* grid = new QGridLayout(meter);
    m_meter = new QComboBox(meter);
    m_meter->setObjectName("meter");
    m_meter->setAccessibleName(tr("Meter"));
    m_meter->addItems({tr("4/4"),
            tr("3/4"),
            tr("6/8 (3 + 3)"),
            tr("7/8 (2 + 2 + 3)"),
            tr("Custom pulses"),
            tr("Unknown")});
    grid->addWidget(m_meter, 0, 0);
    m_pulses = new QSpinBox(meter);
    m_pulses->setRange(1, 64);
    m_pulses->setValue(4);
    m_pulses->setObjectName("pulses");
    m_pulses->setSuffix(tr(" pulses"));
    m_pulses->setAccessibleName(tr("Pulses per bar"));
    m_pulses->setEnabled(false);
    grid->addWidget(m_pulses, 0, 1);
    m_first = new QSpinBox(meter);
    m_first->setRange(0, 64);
    m_first->setSpecialValueText(tr("Normal"));
    m_first->setObjectName("firstBar");
    auto* firstLabel = new QLabel(tr("First bar pulses"), meter);
    firstLabel->setBuddy(m_first);
    grid->addWidget(firstLabel, 1, 0);
    grid->addWidget(m_first, 1, 1);
    m_restart = new QCheckBox(tr("Restart at bar 1"), meter);
    m_restart->setObjectName("restart");
    grid->addWidget(m_restart, 2, 0, 1, 2);
    auto* origin = button(meter, tr("Set &downbeat"), "origin");
    m_removeMeter = button(meter, tr("Clear origin"), "clearOrigin");
    grid->addWidget(origin, 3, 0);
    grid->addWidget(m_removeMeter, 3, 1);
    connect(origin, &QPushButton::clicked, this, &DlgMusicalTimeline::setMeter);
    connect(m_removeMeter, &QPushButton::clicked, this, &DlgMusicalTimeline::removeMeter);
    connect(m_meter, &QComboBox::currentIndexChanged, this, [this](int index) {
        m_pulses->setEnabled(index == Custom);
        m_first->setEnabled(index != UnknownMeter);
        m_restart->setEnabled(index != UnknownMeter);
        if (index != Custom) {
            m_pulses->setValue(index == Four ? 4 : index == Compound ? 2
                                                                     : 3);
            m_pulses->setVisible(index != UnknownMeter);
        } else {
            m_pulses->setVisible(true);
        }
    });
    commands->addStretch();
    auto* footer = new QHBoxLayout;
    layout->addLayout(footer);
    m_undo = button(this, tr("Undo"), "undo");
    m_redo = button(this, tr("Redo"), "redo");
    m_undo->setShortcut(QKeySequence::Undo);
    m_redo->setShortcut(QKeySequence::Redo);
    footer->addWidget(m_undo);
    footer->addWidget(m_redo);
    m_detect = button(this, tr("Detect &phrases"), "detectPhrases");
    m_detect->setToolTip(
            tr("Analyze this track offline. Suggested sections stay private "
               "until you accept and save them."));
    m_detect->setVisible(mixxx::PhraseModel::embedded().valid());
    footer->addWidget(m_detect);
    connect(m_detect, &QPushButton::clicked, this, &DlgMusicalTimeline::detect);
    connect(m_undo, &QPushButton::clicked, this, [this] { history(false); });
    connect(m_redo, &QPushButton::clicked, this, [this] { history(true); });
    m_status = new QLabel(this);
    m_status->setObjectName("timelineStatus");
    m_status->setTextFormat(Qt::PlainText);
    m_status->setWordWrap(true);
    m_status->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    footer->addWidget(m_status, 1);
    m_reload = button(this, tr("Reload"), "reloadTimeline");
    footer->addWidget(m_reload);
    connect(m_reload, &QPushButton::clicked, this, [this] {
        const auto reload = [this] {
            clearSuggestions();
            m_original.reset();
            m_editor.reset();
            m_selection = {};
            m_meterIndex = -1;
            read(false);
        };
        if (m_editor && m_editor->modified()) {
            confirmEdit(this,
                    windowTitle(),
                    tr("Discard your unsaved edits and reload the current timeline?"),
                    QMessageBox::Discard,
                    QMessageBox::Cancel,
                    reload);
        } else {
            reload();
        }
    });
    m_save = button(this, tr("Save"), "saveTimeline");
    m_save->setShortcut(QKeySequence::Save);
    auto* cancel = button(this, tr("Cancel"), "cancelTimeline");
    connect(m_save, &QPushButton::clicked, this, [this] { read(true); });
    connect(cancel, &QPushButton::clicked, this, &DlgMusicalTimeline::reject);
    footer->addWidget(m_save);
    footer->addWidget(cancel);
    if (m_track) {
        connect(m_track.get(), &Track::musicalTimelineChanged, this, [this] {
            const auto published = m_track->getMusicalTimeline();
            if (!m_original || published == m_original || published == m_editor->snapshot()) {
                return;
            }
            m_reader.cancel();
            m_analyzing = m_busy = false;
            clearSuggestions();
            refresh();
            status(tr("The beat grid or timeline changed. Reload to edit the "
                      "current version."),
                    true);
        });
    }
    read(false);
}

void DlgMusicalTimeline::reject() {
    m_reader.cancel();
    QDialog::reject();
}

void DlgMusicalTimeline::status(const QString& text, bool error) {
    m_status->setText(text);
    auto font = m_status->font();
    font.setBold(error);
    m_status->setFont(font);
    m_status->setToolTip(text);
}

void DlgMusicalTimeline::read(bool saving) {
    if (m_busy || (saving && (!m_editor || !m_editor->modified()))) {
        return;
    }
    if (!m_manager || !m_track || !m_track->getId().isValid()) {
        updateActions();
        status(tr("Add this track to the library before editing."), true);
        return;
    }
    m_busy = true;
    updateActions();
    status(saving ? tr("Checking audio before saving…") : tr("Reading the waveform…"));
    m_reader.start(this,
            m_track->getLocation(),
            saving ? mixxx::TimelineReader::Request::Fingerprint
                   : mixxx::TimelineReader::Request::Waveform,
            [this, saving](mixxx::TimelineReader::Result result) {
                m_busy = false;
                if (!m_manager) {
                    updateActions();
                    status(tr("The library has closed."), true);
                    return;
                }
                if (saving) {
                    if (!m_editor->matches(result.source)) {
                        status(tr("Audio changed or could not be read. Your "
                                  "draft is still open."),
                                true);
                    } else if (m_manager->saveTrack(m_track, &*m_editor) !=
                            TrackCollectionManager::SaveTrackResult::Saved) {
                        status(tr("Could not save. Check the grid and library. "
                                  "Your draft is still open."),
                                true);
                    } else {
                        accept();
                        return;
                    }
                    updateActions();
                    return;
                }
                auto& dao = m_manager->internalCollection()->getTrackDAO();
                auto editor = dao.openTimeline(m_track.get(), result.source);
                switch (editor.status()) {
                case Editor::Status::Ready:
                    m_editor.emplace(std::move(editor));
                    m_original = m_editor->snapshot();
                    m_grid = m_track->getBeats();
                    m_strip->setWaveform(std::move(result.peaks));
                    m_frame->setRange(0,
                            m_editor->snapshot()->identity().end.value() -
                                    0.000001);
                    refresh();
                    m_frame->setFocus();
                    status(
                            tr("Click the waveform or enter a source frame to "
                               "place a marker."));
                    break;
                case Editor::Status::Replaced:
                    status(tr("Different audio at this location. Saved edits "
                              "have been preserved."),
                            true);
                    break;
                case Editor::Status::Unsupported:
                    status(tr("A newer timeline format is present. Editing is "
                              "disabled."),
                            true);
                    break;
                case Editor::Status::Invalid:
                    status(tr("The saved timeline is invalid. No edits were "
                              "applied."),
                            true);
                    break;
                default:
                    status(tr("Could not open this track. Check the local "
                              "audio file and library."),
                            true);
                }
                updateActions();
            });
}

void DlgMusicalTimeline::clearSuggestions() {
    m_proposals.clear();
    m_pattern.reset();
    m_analysisSource = {};
}

bool DlgMusicalTimeline::suggestionsCurrent() const {
    return m_manager && m_original && m_track->getMusicalTimeline() == m_original &&
            m_analysisSource.isCurrent(m_track->getLocation());
}

void DlgMusicalTimeline::detect() {
    if (m_analyzing) {
        m_reader.cancel();
        m_analyzing = m_busy = false;
        updateActions();
        status(tr("Detection stopped. Your edits are unchanged."));
        return;
    }
    if (m_busy || !m_editor || !m_manager) {
        return;
    }
    if (!m_proposals.empty() || m_pattern) {
        clearSuggestions();
        refresh();
        status(tr("Suggestions hidden. Your edits are unchanged."));
        return;
    }
    if (m_track->getMusicalTimeline() != m_original) {
        status(tr("This track changed. Reopen the timeline to analyze it."), true);
        return;
    }
    const auto rate = m_original->identity().rate.value();
    std::vector<double> grid;
    for (auto pulse : m_strip->view().pulses) {
        grid.push_back(pulse.value() / rate);
    }
    m_analyzing = m_busy = true;
    updateActions();
    status(tr("Detecting phrases on this computer…"));
    m_reader.start(
            this,
            m_track->getLocation(),
            mixxx::TimelineReader::Request::Phrases,
            [this](mixxx::TimelineReader::Result result) {
                showSuggestions(std::move(result));
            },
            std::move(grid));
}

void DlgMusicalTimeline::showSuggestions(mixxx::TimelineReader::Result result) {
    m_analyzing = m_busy = false;
    m_analysisSource = std::move(result.source);
    if (!suggestionsCurrent() || !m_editor->matches(m_analysisSource)) {
        clearSuggestions();
        updateActions();
        status(tr("Audio or grid changed, or analysis failed. Your edits are unchanged."), true);
        return;
    }
    const auto& identity = m_original->identity();
    const auto roleName = [](mixxx::PhraseBoundary::Role role) -> QString {
        using Role = mixxx::PhraseBoundary::Role;
        switch (role) {
        case Role::Intro:
            return tr("Intro");
        case Role::Buildup:
            return tr("Buildup");
        case Role::Drop:
            return tr("Drop");
        case Role::Breakdown:
            return tr("Breakdown");
        case Role::Outro:
            return tr("Outro");
        case Role::Groove:
            return tr("Groove");
        }
        return {};
    };
    const QUuid scope(QStringLiteral("{6dbff52f-8909-4c8c-9c2e-9320f0d9788c}"));
    for (const auto& boundary : result.boundaries) {
        const Frame frame(static_cast<double>(boundary.step) * identity.rate.value() /
                mixxx::PhraseFeatures::kFramesPerSecond);
        const QByteArray key = identity.audioFingerprint + QByteArray::number(boundary.step);
        const auto id = QUuid::createUuidV5(scope, key);
        m_proposals.push_back({id,
                frame,
                Timeline::Kind::SectionEdge,
                Timeline::Source::Generated,
                boundary.role ? roleName(*boundary.role) : QString()});
    }
    m_pattern = result.meter;
    refresh();
    const auto& points = m_strip->view().timeline->points();
    const auto isSuggestion = [](const auto& point) {
        return point.source == Timeline::Source::Generated;
    };
    const auto count = std::count_if(points.begin(), points.end(), isSuggestion);
    if (count > 0) {
        selectPoint(std::find_if(points.begin(), points.end(), isSuggestion)->id);
        status(count == 1 ? tr("Review the suggested section before saving.")
                          : tr("Review the %1 suggested sections before saving.").arg(count));
    } else {
        status(tr("No new section changes found. You can still add markers by hand."));
    }
}

void DlgMusicalTimeline::review(Editor::Decision decision) {
    const auto* point = selected();
    if (!point || point->source != Timeline::Source::Generated || m_busy) {
        return;
    }
    if (!suggestionsCurrent()) {
        clearSuggestions();
        refresh();
        status(tr("This track changed. Reopen the timeline to analyze it."), true);
        return;
    }
    auto proposal = *point;
    const auto at = proposal.frame;
    if (decision == Editor::Decision::Accept) {
        proposal.role = m_role->text().trimmed();
    }
    const auto changed = m_editor->review(revision(), std::move(proposal), decision);
    finishEdit(changed, tr("The suggestion is no longer available."));
    if (changed) {
        const auto& points = m_strip->view().timeline->points();
        const auto next = std::find_if(points.begin(), points.end(), [&](const auto& entry) {
            return entry.source == Timeline::Source::Generated && entry.frame > at;
        });
        if (next != points.end()) {
            selectPoint(next->id);
        }
    }
}

void DlgMusicalTimeline::usePattern() {
    if (m_busy || !m_pattern || !m_editor || !m_editor->snapshot()->meter().empty()) {
        return;
    }
    const auto& pulses = m_strip->view().pulses;
    const auto origin = static_cast<size_t>(m_pattern->firstDownbeat);
    if (!suggestionsCurrent() || origin >= pulses.size()) {
        clearSuggestions();
        refresh();
        status(tr("This track changed. Reopen the timeline to analyze it."), true);
        return;
    }
    const auto count = static_cast<uint32_t>(m_pattern->pulses);
    Timeline::MeterSection section{pulses[origin], count, 0, {}};
    const bool changed = m_editor->setMeter(revision(), {section});
    if (changed) {
        m_selection = {};
        m_meterIndex = 0;
    }
    finishEdit(changed, tr("Could not apply the proposed bar pattern."));
}

uint64_t DlgMusicalTimeline::revision() const {
    return m_editor->snapshot()->editRevision();
}

const DlgMusicalTimeline::Timeline::Point* DlgMusicalTimeline::selected() const {
    if (!m_editor || m_selection.isNull()) {
        return nullptr;
    }
    const auto& points = m_strip->view().timeline->points();
    const auto it = std::find_if(points.begin(),
            points.end(),
            [this](const auto& point) { return point.id == m_selection; });
    return it != points.end() ? &*it : nullptr;
}

void DlgMusicalTimeline::updateActions() {
    const bool current = m_original && m_track->getMusicalTimeline() == m_original;
    const bool ready = !m_busy && current && m_manager;
    m_reload->setVisible(!m_busy && !current && m_manager && m_track);
    m_body->setEnabled(ready);
    m_undo->setEnabled(ready && m_editor->canUndo());
    m_redo->setEnabled(ready && m_editor->canRedo());
    m_save->setEnabled(ready && m_editor->modified());
    const auto* point = selected();
    const bool suggestion = point && point->source == Timeline::Source::Generated;
    const bool canEdit = point && !suggestion;
    m_move->setEnabled(canEdit);
    m_remove->setEnabled(canEdit);
    m_earlier->setEnabled(canEdit);
    m_later->setEnabled(canEdit);
    m_detect->setEnabled(m_analyzing || ready);
    m_detect->setText(m_analyzing ? tr("Stop detection")
                    : (!m_proposals.empty() || m_pattern)
                    ? tr("Hide suggestions")
                    : tr("Detect &phrases"));
    m_acceptSuggestion->setVisible(!m_proposals.empty());
    m_dismissSuggestion->setVisible(!m_proposals.empty());
    m_acceptSuggestion->setEnabled(suggestion);
    m_dismissSuggestion->setEnabled(suggestion);
    const auto& pulses = m_strip->view().pulses;
    const bool offerBars = m_pattern && m_editor && m_editor->snapshot()->meter().empty() &&
            static_cast<size_t>(m_pattern->firstDownbeat) < pulses.size();
    if (offerBars) {
        m_usePattern->setText(tr("Use %1-beat bars from %2")
                        .arg(m_pattern->pulses)
                        .arg(timeText(pulses[m_pattern->firstDownbeat])));
        m_usePattern->setMinimumWidth(m_usePattern->sizeHint().width());
    }
    m_usePattern->setVisible(offerBars);
    m_remove->setText(point && point->kind == Timeline::Kind::SectionEdge
                    ? tr("&Merge…")
                    : tr("&Remove…"));
    m_removeMeter->setEnabled(m_meterIndex >= 0);
}

QString DlgMusicalTimeline::timeText(Frame frame) const {
    const auto rate = m_editor->snapshot()->identity().rate.value();
    const auto ms = qRound64(frame.value() * 1000 / rate);
    return QStringLiteral("%1:%2.%3")
            .arg(ms / 60000)
            .arg(ms / 1000 % 60, 2, 10, QLatin1Char('0'))
            .arg(ms % 1000, 3, 10, QLatin1Char('0'));
}

QString DlgMusicalTimeline::barText(Frame frame) const {
    const auto& bars = m_strip->view().bars;
    auto it = std::upper_bound(
            bars.begin(), bars.end(), frame, [](Frame f, const auto& bar) {
                return f < bar.start;
            });
    if (it != bars.begin()) {
        --it;
        if (it->number) {
            return QString::number(it->number);
        }
        if (it->kind == Timeline::Bar::Kind::Pickup) {
            return tr("Pickup");
        }
    }
    return tr("Unknown");
}

void DlgMusicalTimeline::cursor(Frame frame) {
    if (!m_editor || !frame.isValid() || frame.value() < 0 ||
            frame >= m_editor->snapshot()->identity().end) {
        return;
    }
    m_cursor = frame;
    const QSignalBlocker blocker(m_frame);
    m_frame->setValue(frame.value());
    m_strip->setCursorFrame(frame, m_selection);
    m_time->setText(tr("%1   ·   Bar %2").arg(timeText(frame), barText(frame)));
}

void DlgMusicalTimeline::refresh() {
    auto state = m_editor->preview(m_proposals);
    if (!state) {
        clearSuggestions();
        state = m_editor->snapshot();
    }
    m_strip->setLayoutData({state, m_grid});
    const QSignalBlocker blocker(m_list);
    m_list->clear();
    QTreeWidgetItem* current = nullptr;
    auto row = [&](Frame frame,
                       const QString& kind,
                       const QString& role,
                       const QString& source) {
        auto* item = new QTreeWidgetItem(
                m_list, {timeText(frame), barText(frame), kind, role, source});
        item->setData(0, kFrame, frame.value());
        item->setToolTip(0, tr("Source frame %1").arg(QString::number(frame.value(), 'g', 16)));
        item->setToolTip(3, role);
        return item;
    };
    auto segment = state->meter().begin();
    QStringList groups;
    auto addMetersThrough = [&](Frame through) {
        while (segment != state->meter().end() && segment->origin.value_or(Frame(0)) <= through) {
            const auto index = static_cast<int>(segment - state->meter().begin());
            QString meter = segment->pulses ? tr("%1 pulses").arg(segment->pulses) : tr("Unknown");
            if (!segment->groups.empty()) {
                if (std::all_of(segment->groups.begin(),
                            segment->groups.end(),
                            [](uint32_t count) { return count == 1; })) {
                    meter = QStringLiteral("%1/%2")
                                    .arg(segment->pulses)
                                    .arg(segment->denominator);
                } else {
                    groups.clear();
                    for (auto count : segment->groups) {
                        groups.append(QString::number(count));
                    }
                    meter = QStringLiteral("(%1)/%2")
                                    .arg(groups.join("+"))
                                    .arg(segment->denominator);
                }
            }
            if (segment->firstBarPulses) {
                meter += tr(" · first %1").arg(segment->firstBarPulses);
            }
            auto* item = row(segment->origin.value_or(Frame(0)),
                    segment->origin ? tr("Downbeat") : tr("Meter only"),
                    meter,
                    tr("Manual"));
            item->setData(0, kMeter, index);
            if (m_meterIndex == index) {
                current = item;
            }
            ++segment;
        }
    };
    for (const auto& point : state->points()) {
        addMetersThrough(point.frame);
        QString source;
        switch (point.source) {
        case Timeline::Source::Manual:
            source = tr("Manual");
            break;
        case Timeline::Source::Accepted:
            source = tr("Accepted");
            break;
        case Timeline::Source::Imported:
            source = tr("Imported");
            break;
        case Timeline::Source::Generated:
            source = tr("Suggestion");
            break;
        }
        auto* item = row(point.frame,
                point.kind == Timeline::Kind::SectionEdge ? tr("Section") : tr("Cut"),
                point.role,
                source);
        item->setData(0, kId, point.id);
        if (m_selection == point.id) {
            current = item;
        }
    }
    addMetersThrough(state->identity().end);
    m_list->setCurrentItem(current);
    if (current) {
        m_list->scrollToItem(current);
    }
    selectRow(current);
}

void DlgMusicalTimeline::selectPoint(const QUuid& id) {
    for (int i = 0; i < m_list->topLevelItemCount(); ++i) {
        auto* item = m_list->topLevelItem(i);
        if (item->data(0, kId).toUuid() == id) {
            if (m_list->currentItem() == item) {
                selectRow(item);
            } else {
                m_list->setCurrentItem(item);
            }
            return;
        }
    }
}

void DlgMusicalTimeline::selectRow(QTreeWidgetItem* item) {
    m_selection = item ? item->data(0, kId).toUuid() : QUuid();
    m_meterIndex = item && item->data(0, kMeter).isValid() ? item->data(0, kMeter).toInt() : -1;
    if (const auto* point = selected()) {
        m_role->setText(point->role);
    } else if (m_meterIndex >= 0) {
        const auto& section = m_editor->snapshot()->meter().at(m_meterIndex);
        int preset = section.pulses ? Custom : UnknownMeter;
        if (section.denominator == 4 && section.groups == std::vector<uint32_t>{1, 1, 1, 1}) {
            preset = Four;
        } else if (section.denominator == 4 && section.groups == std::vector<uint32_t>{1, 1, 1}) {
            preset = Three;
        } else if (section.denominator == 8 && section.groups == std::vector<uint32_t>{3, 3}) {
            preset = Compound;
        } else if (section.denominator == 8 && section.groups == std::vector<uint32_t>{2, 2, 3}) {
            preset = Seven;
        }
        m_meter->setCurrentIndex(preset);
        m_pulses->setValue(static_cast<int>(section.pulses));
        m_first->setValue(static_cast<int>(section.firstBarPulses));
        m_restart->setChecked(section.restartNumbering);
    }
    cursor(item ? Frame(item->data(0, kFrame).toDouble()) : m_cursor);
    updateActions();
}

DlgMusicalTimeline::Frame DlgMusicalTimeline::snapped(Frame value) const {
    return m_strip->view().snap(value,
            static_cast<mixxx::TimelineLayout::Snap>(m_snap->currentIndex()));
}

void DlgMusicalTimeline::finishEdit(bool changed, const QString& error) {
    if (!changed) {
        status(error, true);
        return;
    }
    refresh();
    status(tr("Draft changed. Save to apply your edits."));
}

void DlgMusicalTimeline::add(Timeline::Kind kind) {
    const auto frame = snapped(m_cursor);
    if (!frame.isValid()) {
        status(tr("No snap target. Select Free or set a matching beat grid."), true);
        return;
    }
    const auto id = QUuid::createUuid();
    const auto role = kind == Timeline::Kind::SectionEdge ? m_role->text().trimmed() : QString();
    const auto changed = m_editor->edit(
            revision(), {id, frame, kind, Timeline::Source::Manual, role});
    if (changed) {
        m_selection = id;
        m_meterIndex = -1;
    }
    finishEdit(changed, tr("There is already a marker of this kind here."));
}

void DlgMusicalTimeline::move(Frame frame, bool snap) {
    if (!selected() || selected()->source == Timeline::Source::Generated) {
        return;
    }
    const auto target = snap ? snapped(frame) : frame;
    if (!target.isValid()) {
        status(tr("No matching beat or bar. Choose Free to move without snapping."), true);
        return;
    }
    const auto role = selected()->kind == Timeline::Kind::SectionEdge
            ? m_role->text().trimmed()
            : selected()->role;
    const auto changed = m_editor->move(revision(), m_selection, target, role);
    finishEdit(changed,
            tr("Choose a different frame between neighboring markers or change "
               "the role."));
}

void DlgMusicalTimeline::nudge(double amount) {
    if (const auto* point = selected()) {
        move(point->frame + amount, false);
    } else {
        cursor(m_cursor + amount);
    }
}

void DlgMusicalTimeline::remove() {
    const auto* point = selected();
    if (!point) {
        return;
    }
    const bool merge = point->kind == Timeline::Kind::SectionEdge;
    const auto id = point->id;
    const auto expected = revision();
    const auto position = timeText(point->frame);
    const auto question = merge
            ? tr("Remove the boundary at %1 and merge this section into the previous one? "
                 "The following section keeps its own boundary. Playable cuts stay in place.")
                      .arg(position)
            : tr("Remove the playable cut at %1? Section boundaries stay in place.").arg(position);
    confirmEdit(this,
            merge ? tr("Merge sections") : tr("Remove cut"),
            question,
            QMessageBox::Yes,
            QMessageBox::No,
            [this, expected, id] {
                if (!m_editor) {
                    return;
                }
                // The draft and its history are private to the GUI thread.
                // Validate after the edit, before any signals or repaint can
                // expose it, so a concurrent grid replacement wins.
                auto previous = *m_editor;
                const bool changed = m_editor->remove(expected, id);
                if (!m_original || m_original != m_track->getMusicalTimeline()) {
                    *m_editor = std::move(previous);
                    return;
                }
                finishEdit(changed, tr("The selected marker changed. Select it again."));
            });
}

void DlgMusicalTimeline::setMeter() {
    const auto frame = snapped(m_cursor);
    if (!frame.isValid()) {
        status(tr("No snap target. Use Beat to place a downbeat on the grid, "
                  "or Free to keep the frame."),
                true);
        return;
    }
    Timeline::MeterSection section;
    section.origin = frame;
    switch (m_meter->currentIndex()) {
    case Four:
        section = {frame, 4, 4, {1, 1, 1, 1}};
        break;
    case Three:
        section = {frame, 3, 4, {1, 1, 1}};
        break;
    case Compound:
        section = {frame, 2, 8, {3, 3}};
        break;
    case Seven:
        section = {frame, 3, 8, {2, 2, 3}};
        break;
    case Custom:
        section.pulses = static_cast<uint32_t>(m_pulses->value());
        break;
    default:
        break;
    }
    if (section.pulses) {
        section.firstBarPulses = static_cast<uint32_t>(m_first->value());
        section.restartNumbering = m_restart->isChecked();
    }
    auto sections = m_editor->snapshot()->meter();
    if (!sections.empty() && !sections.front().origin) {
        sections.clear();
    }
    auto it = std::lower_bound(sections.begin(),
            sections.end(),
            frame,
            [](const auto& value, Frame f) { return *value.origin < f; });
    const auto index = static_cast<int>(it - sections.begin());
    if (it != sections.end() && it->origin == frame) {
        *it = section;
    } else {
        sections.insert(it, section);
    }
    const bool changed = m_editor->setMeter(revision(), std::move(sections));
    if (changed) {
        m_selection = {};
        m_meterIndex = index;
    }
    finishEdit(changed, tr("No meter change at this position."));
    if (changed && section.pulses &&
            !std::binary_search(m_strip->view().pulses.begin(),
                    m_strip->view().pulses.end(),
                    frame)) {
        status(tr("Origin stored off the grid. Use Beat snap to see numbered bars."));
    }
}

void DlgMusicalTimeline::removeMeter() {
    auto sections = m_editor->snapshot()->meter();
    if (m_meterIndex >= 0 && static_cast<size_t>(m_meterIndex) < sections.size()) {
        sections.erase(sections.begin() + m_meterIndex);
        m_meterIndex = -1;
        finishEdit(m_editor->setMeter(revision(), std::move(sections)),
                tr("Could not clear this origin."));
    }
}

void DlgMusicalTimeline::history(bool redo) {
    m_meterIndex = -1;
    finishEdit(redo ? m_editor->redo(revision()) : m_editor->undo(revision()),
            tr("No more edits in this direction."));
}
