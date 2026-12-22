#pragma once

#include <QObject>
#include <memory>

class QNetworkAccessManager;
class QNetworkReply;

namespace atk {

/// One anonymous request for the public JP release metadata. The transport
/// is created only on demand, never during an offline startup.
class UpdateChecker final : public QObject {
    Q_OBJECT
public:
    UpdateChecker();
    explicit UpdateChecker(std::unique_ptr<QNetworkAccessManager> transport);
    ~UpdateChecker() override;

    static bool isNewer(const QString& candidate, const QString& installed);
    bool busy() const { return m_reply != nullptr; }
    void start();
    void cancel();

signals:
    /// Empty on failure. Never pass URLs or release text from the network to the UI.
    void finished(const QString& version);

private:
    std::unique_ptr<QNetworkAccessManager> m_transport;
    QNetworkReply* m_reply = nullptr;
};

} // namespace atk
