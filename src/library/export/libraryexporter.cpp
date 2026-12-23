#include "library/export/libraryexporter.h"

#include <QMessageBox>
#include <QProgressDialog>

#ifdef __ENGINEPRIME__
#include "library/export/engineprimeexportjob.h"
#include "library/export/engineprimeexportrequest.h"
#endif
#include "library/export/rekordboxexportjob.h"
#include "moc_libraryexporter.cpp"
#include "util/parented_ptr.h"

namespace mixxx {

LibraryExporter::LibraryExporter(QWidget* parent,
        UserSettingsPointer pConfig,
        TrackCollectionManager* pTrackCollectionManager)
        : QWidget{parent},
          m_pConfig{std::move(pConfig)},
          m_pTrackCollectionManager{pTrackCollectionManager} {
}

void LibraryExporter::requestExportWithOptionalInitialSelection(
        std::optional<CrateId> initialSelectedCrateId,
        std::optional<int> initialSelectedPlaylistId) {
    if (!m_pDialog) {
        m_pDialog = make_parented<DlgLibraryExport>(
                this, m_pConfig, m_pTrackCollectionManager);
#ifdef __ENGINEPRIME__
        connect(m_pDialog.get(),
                &DlgLibraryExport::startEnginePrimeExport,
                this,
                &LibraryExporter::beginEnginePrimeExport);
#endif
        connect(m_pDialog.get(),
                &DlgLibraryExport::startRekordboxExport,
                this,
                &LibraryExporter::beginRekordboxExport);
    } else {
        m_pDialog->show();
        m_pDialog->raise();
        m_pDialog->setWindowState(
                (m_pDialog->windowState() & ~Qt::WindowMinimized) |
                Qt::WindowActive);
    }

    m_pDialog->refresh();
    m_pDialog->setInitialSelection(initialSelectedCrateId, initialSelectedPlaylistId);
}

#ifdef __ENGINEPRIME__
void LibraryExporter::beginEnginePrimeExport(
        QSharedPointer<EnginePrimeExportRequest> pRequest) {
    runJob(make_parented<EnginePrimeExportJob>(
                   this,
                   m_pTrackCollectionManager,
                   pRequest),
            tr("Exporting to Engine DJ..."));
}
#endif

void LibraryExporter::beginRekordboxExport(const RekordboxExportRequest& request) {
    runJob(make_parented<RekordboxExportJob>(
                   this,
                   m_pTrackCollectionManager,
                   request),
            tr("Exporting to Rekordbox device..."));
}

void LibraryExporter::runJob(LibraryExportJob* pJob, const QString& progressText) {
    // Note that the job will run in a background thread.
    connect(pJob, &LibraryExportJob::finished, pJob, &QObject::deleteLater);

    // TODO(XXX) The conclusion of the export (succeeded/failed) could be better
    //  presented as a user notification, rather than using a message box, if
    //  such functionality is added to Mixxx.
    connect(pJob,
            &LibraryExportJob::completed,
            this,
            [](int numTracks, int numCrates, int numPlaylists, int numTracksSkipped) {
                QString message =
                        tr("Exported %1 track(s), %2 crate(s), and %3 playlist(s).")
                                .arg(numTracks)
                                .arg(numCrates)
                                .arg(numPlaylists);
                if (numTracksSkipped > 0) {
                    message += QStringLiteral("\n\n") +
                            tr("%1 track(s) were skipped, because the file is "
                               "missing or its format is not supported.")
                                    .arg(numTracksSkipped);
                }
                QMessageBox::information(nullptr, tr("Export Completed"), message);
            });
    connect(pJob,
            &LibraryExportJob::failed,
            this,
            [](const QString& message) {
                QMessageBox::critical(nullptr, tr("Export Failed"), message);
            });

    // Construct a dialog to monitor job progress and offer cancellation.
    auto pProgressDlg = make_parented<QProgressDialog>(this);
    pProgressDlg->setLabelText(progressText);
    pProgressDlg->setMinimumDuration(0);
    connect(pJob,
            &LibraryExportJob::jobMaximum,
            pProgressDlg,
            &QProgressDialog::setMaximum);
    connect(pJob,
            &LibraryExportJob::jobProgress,
            pProgressDlg,
            &QProgressDialog::setValue);
    connect(pJob, &LibraryExportJob::finished, pProgressDlg, &QObject::deleteLater);
    connect(pProgressDlg,
            &QProgressDialog::canceled,
            pJob,
            &LibraryExportJob::slotCancel);

    pJob->start();
}

} // namespace mixxx
