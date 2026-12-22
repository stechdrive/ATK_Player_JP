#include "core/UpdateChecker.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QRegularExpression>
#include <QTimer>
#include <array>
#include <optional>
#include <utility>

namespace atk {
namespace {
constexpr qint64 kResponseLimit = 512 * 1024;
constexpr int kTimeoutMs = 5000;

// Match publish_portable.py. A JP revision is numeric (jp.10 follows jp.9).
using Version = std::array<int, 4>;
std::optional<Version> parseVersion(const QString& text)
{
    static const QRegularExpression pattern(QStringLiteral(
        R"(\A(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)-jp\.([1-9][0-9]*)\z)"));
    if (text.size() > 48) return {};
    const auto match = pattern.match(text);
    if (!match.hasMatch()) return {};
    Version result{};
    for (int i = 0; i < 4; ++i) {
        bool ok = false;
        result[i] = match.capturedView(i + 1).toInt(&ok);
        if (!ok) return {};
    }
    return result;
}

QString publishedVersion(const QByteArray& data)
{
    const auto release = QJsonDocument::fromJson(data).object();
    const auto version = release.value(QStringLiteral("tag_name")).toString();
    if (!parseVersion(version) || release.value(QStringLiteral("draft")).toBool(true)
        || release.value(QStringLiteral("prerelease")).toBool(true)) return {};

    bool zip = false, checksum = false;
    const auto assets = release.value(QStringLiteral("assets")).toArray();
    for (const auto& item : assets) {
        const auto asset = item.toObject();
        if (asset.value(QStringLiteral("state")).toString() != QLatin1String("uploaded")
            || asset.value(QStringLiteral("size")).toInteger() <= 0) continue;
        const auto name = asset.value(QStringLiteral("name")).toString();
        if (name == QLatin1String("ATK-Player-JP-Windows-x64.zip")) zip = true;
        if (name == QLatin1String("ATK-Player-JP-Windows-x64.zip.sha256")) checksum = true;
    }
    return zip && checksum ? version : QString{};
}
} // namespace

UpdateChecker::UpdateChecker() = default;
UpdateChecker::UpdateChecker(std::unique_ptr<QNetworkAccessManager> transport)
    : m_transport(std::move(transport)) {}
UpdateChecker::~UpdateChecker() { cancel(); }

bool UpdateChecker::isNewer(const QString& candidate, const QString& installed)
{
    const auto latest = parseVersion(candidate);
    const auto current = parseVersion(installed);
    return latest && current && *latest > *current;
}

void UpdateChecker::start()
{
    if (busy()) return;
    if (!m_transport) m_transport = std::make_unique<QNetworkAccessManager>();
    QNetworkRequest request(QUrl(QStringLiteral(
        "https://api.github.com/repos/stechdrive/ATK_Player_JP/releases/latest")));
    request.setRawHeader("User-Agent", "ATK-Player-JP");
    request.setRawHeader("Accept", "application/vnd.github+json");
    request.setRawHeader("X-GitHub-Api-Version", "2026-03-10");
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    request.setAttribute(QNetworkRequest::CookieLoadControlAttribute, QNetworkRequest::Manual);
    request.setAttribute(QNetworkRequest::CookieSaveControlAttribute, QNetworkRequest::Manual);
    request.setAttribute(QNetworkRequest::AuthenticationReuseAttribute, QNetworkRequest::Manual);
    m_reply = m_transport->get(request);
    m_reply->setReadBufferSize(kResponseLimit + 1);
    connect(m_reply, &QNetworkReply::readyRead, this, [this] {
        if (m_reply->bytesAvailable() > kResponseLimit) m_reply->abort();
    });
    // A wall-clock deadline also covers DNS, TLS and a server trickling bytes.
    QTimer::singleShot(kTimeoutMs, m_reply, &QNetworkReply::abort);
    connect(m_reply, &QNetworkReply::finished, this, [this] {
        auto* reply = std::exchange(m_reply, nullptr);
        reply->deleteLater();
        QString version;
        if (reply->error() == QNetworkReply::NoError
            && reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() == 200
            && reply->bytesAvailable() <= kResponseLimit) {
            version = publishedVersion(reply->readAll());
        }
        emit finished(version);
    });
}

void UpdateChecker::cancel()
{
    if (auto* reply = std::exchange(m_reply, nullptr)) {
        reply->disconnect(this);
        reply->abort();
        reply->deleteLater();
    }
}

} // namespace atk
