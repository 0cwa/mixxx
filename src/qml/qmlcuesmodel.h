#pragma once
#include <QAbstractListModel>
#include <memory>

#include "track/cue.h"

namespace mixxx {
namespace qml {

class QmlCuesModel : public QAbstractListModel {
    Q_OBJECT
  public:
    enum Roles {
        StartPositionRole = Qt::UserRole + 1,
        EndPositionRole,
        LabelRole,
        IsLoopRole,
        HotcueNumberRole,
        ColorRole,
        IsActiveLoopRole,
    };
    Q_ENUM(Roles)

    explicit QmlCuesModel(QObject* pParent = nullptr);

    void setCues(QList<CuePointer> cues);
    /// Returns null if there is no such row
    CuePointer getCue(int row) const;

    QVariant data(const QModelIndex& index, int role) const override;
    int rowCount(const QModelIndex& parent) const override;
    QHash<int, QByteArray> roleNames() const override;
    Q_INVOKABLE QVariant get(int row) const;

  private:
    QList<CuePointer> m_cues;
};

} // namespace qml
} // namespace mixxx
