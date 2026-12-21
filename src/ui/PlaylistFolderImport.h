#pragma once

#include "media/ImageSource.h"

#include <QObject>
#include <QQueue>

#include <atomic>
#include <memory>

class QProgressDialog;
class QMessageBox;

namespace atk::project { class Project; }
namespace atk::review { struct PlaylistScan; struct PlaylistImportResult; }

namespace atk::ui {

/// Serialises drops in gesture order. The window owns this controller and
/// stops and joins its probe thread before either object is destroyed.
class PlaylistFolderImport : public QObject {
    Q_OBJECT
public:
    PlaylistFolderImport(project::Project* project, QObject* worker, QWidget* window);
    void enqueue(const QStringList& paths, bool recursive, const media::ImageSourceOptions& options);
    void cancelAll();

signals:
    void completed(int added, int duplicates, int unreadable, bool wasEmpty);

private:
    void startNext();
    void scanned(review::PlaylistScan scan);
    void check(review::PlaylistScan scan, bool asStills);
    void finish(review::PlaylistImportResult result);
    void clearActive();

    struct Request {
        QStringList paths;
        bool recursive;
        media::ImageSourceOptions options;
    };
    project::Project* m_project;
    QObject* m_worker;
    QWidget* m_window;
    QQueue<Request> m_pending;
    std::shared_ptr<std::atomic_bool> m_cancel;
    QProgressDialog* m_progress = nullptr;
    QMessageBox* m_prompt = nullptr;
};

} // namespace atk::ui
