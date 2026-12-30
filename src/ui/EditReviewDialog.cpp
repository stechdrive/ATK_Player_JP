#include "ui/EditReviewDialog.h"

#include "timeline/Timecode.h"
#include "ui/Theme.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QGridLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPromise>
#include <QPushButton>
#include <QSaveFile>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QThreadPool>
#include <QVBoxLayout>

#include <cmath>

namespace atk::ui {
namespace {

constexpr auto maxProfileSize = 128 * 1024;
constexpr auto maxOffset = 480000;

struct Inspection {
    timeline::EditReview index;
    media::EditAudioSelection source;
};

QString fpsLabel(media::FrameRate rate)
{
    const auto label = QString::number(rate.toDouble(), 'g', 6);
    return rate.denominator == 1 ? label
        : QStringLiteral("%1  (%2/%3)").arg(label).arg(rate.numerator).arg(rate.denominator);
}

} // namespace

QByteArray EditReviewProfile::serialize() const
{
    return QJsonDocument(QJsonObject{
        {QStringLiteral("version"), 1}, {QStringLiteral("edls"), QJsonArray::fromStringList(edls)},
        {QStringLiteral("guide"), guide}, {QStringLiteral("numerator"), rate.numerator},
        {QStringLiteral("denominator"), rate.denominator}, {QStringLiteral("startTC"), startTC},
        {QStringLiteral("board"), board}, {QStringLiteral("tail"), tail},
        {QStringLiteral("offset48k"), offset48k}, {QStringLiteral("editOnly"), editOnly}
    }).toJson();
}

std::optional<EditReviewProfile> EditReviewProfile::parse(const QByteArray& data)
{
    if (data.size() > maxProfileSize) return {};
    const auto obj = QJsonDocument::fromJson(data).object();
    if (obj.value(QStringLiteral("version")).toInt() != 1) return {};
    EditReviewProfile p;
    for (const auto& value : obj.value(QStringLiteral("edls")).toArray()) {
        const auto path = value.toString();
        if (!QFileInfo(path).isAbsolute() || !path.endsWith(QStringLiteral(".edl"), Qt::CaseInsensitive)) return {};
        p.edls << path;
    }
    p.guide = obj.value(QStringLiteral("guide")).toString();
    p.startTC = obj.value(QStringLiteral("startTC")).toString();
    p.rate = {obj.value(QStringLiteral("numerator")).toInt(), obj.value(QStringLiteral("denominator")).toInt()};
    p.board = obj.value(QStringLiteral("board")).toInt(-1);
    p.tail = obj.value(QStringLiteral("tail")).toInt(-1);
    p.offset48k = obj.value(QStringLiteral("offset48k")).toInt(maxOffset + 1);
    p.editOnly = obj.value(QStringLiteral("editOnly")).toBool(true);
    if (p.edls.isEmpty() || p.edls.size() > 32 || !QFileInfo(p.guide).isAbsolute()
        || !p.rate.isValid() || p.rate.toDouble() < 1 || p.rate.toDouble() > 240
        || p.board < 0 || p.board > 9999 || p.tail < 0 || p.tail > 9999
        || p.offset48k < -maxOffset || p.offset48k > maxOffset
        || timeline::timecode::toFrame(p.startTC, p.rate) < 0) return {};
    return p;
}

EditReviewDialog::EditReviewDialog(const EditReviewProfile& profile, QWidget* parent)
    : QDialog(parent)
{
    setObjectName(QStringLiteral("EditReviewDialog"));
    setWindowTitle(tr("Edit Audio Review"));
    setWindowFlag(Qt::WindowContextHelpButtonHint, false);
    setWindowModality(Qt::WindowModal);
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(20, 18, 20, 16);
    layout->setSpacing(14);
    const auto label = [this](const QString& title) {
        auto* l = new QLabel(title, this);
        l->setTextFormat(Qt::PlainText);
        return l;
    };
    const auto button = [this](const QString& title, auto slot) {
        auto* b = new QPushButton(title, this);
        b->setAutoDefault(false);
        connect(b, &QPushButton::clicked, this, slot);
        return b;
    };
    auto* description = label(tr("Select the picture EDLs from one edit. ATK looks for a mix WAV first, "
                                 "then an embedded AAF mix. Check the source and start TC before playback."));
    description->setWordWrap(true);
    layout->addWidget(description);
    auto* files = new QGridLayout;
    files->setHorizontalSpacing(12);
    files->setVerticalSpacing(8);
    files->setColumnStretch(1, 1);
    files->addWidget(label(tr("Picture EDLs")), 0, 0);
    files->addWidget(label(tr("Guide / mix")), 1, 0);
    m_files = label({});
    m_audio = label({});
    m_audio->setObjectName(QStringLiteral("EditAudioSource"));
    for (auto* l : {m_files, m_audio}) {
        l->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        l->setWordWrap(true);
    }
    files->addWidget(m_files, 0, 1, 1, 2);
    files->addWidget(m_audio, 1, 1);
    auto* choose = button(tr("Select EDLs…"), &EditReviewDialog::chooseEdls);
    choose->setObjectName(QStringLiteral("EditChooseEdls"));
    files->addWidget(choose, 0, 3);
    m_find = button(tr("Auto"), [this] { selectEdit(m_edls); });
    m_find->setObjectName(QStringLiteral("EditFindAudio"));
    files->addWidget(m_find, 1, 2);
    auto* audio = button(tr("Select audio…"), &EditReviewDialog::chooseGuide);
    audio->setObjectName(QStringLiteral("EditChooseAudio"));
    files->addWidget(audio, 1, 3);
    layout->addLayout(files);

    auto* form = new QGridLayout;
    form->setHorizontalSpacing(12);
    form->setVerticalSpacing(8);
    m_rate = new QComboBox(this);
    m_rate->setObjectName(QStringLiteral("EditRate"));
    for (auto r : {media::FrameRate{24000, 1001}, {24, 1}, {25, 1}, {30000, 1001}, {30, 1},
                   {48, 1}, {50, 1}, {60000, 1001}, {60, 1}})
        m_rate->addItem(fpsLabel(r), QVariant::fromValue(r));
    form->addWidget(label(tr("Edit fps")), 0, 0);
    form->addWidget(m_rate, 0, 1);
    form->addWidget(label(tr("Audio start TC")), 0, 2);
    m_origin = new QLineEdit(this);
    m_origin->setObjectName(QStringLiteral("EditOrigin"));
    m_origin->setMaxLength(16);
    m_origin->setMinimumWidth(fontMetrics().horizontalAdvance(QStringLiteral("000:00:00:000")) + 28);
    m_origin->setPlaceholderText(QStringLiteral("HH:MM:SS:FF"));
    form->addWidget(m_origin, 0, 3);
    m_embedded = button(tr("Embedded TC"), [this] { m_origin->setText(m_info.timecode); });
    form->addWidget(m_embedded, 0, 4);
    const auto spin = [this](const QString& name, int min, int max) {
        auto* result = new QSpinBox(this);
        result->setObjectName(name);
        result->setRange(min, max);
        return result;
    };
    m_leader = spin(QStringLiteral("EditLeader"), 0, 9999);
    m_tail = spin(QStringLiteral("EditTail"), 0, 9999);
    m_offset = spin(QStringLiteral("EditOffset"), -maxOffset, maxOffset);
    form->addWidget(label(tr("Leader (frames)")), 1, 0);
    form->addWidget(m_leader, 1, 1);
    form->addWidget(label(tr("Tail (frames)")), 1, 2);
    form->addWidget(m_tail, 1, 3);
    form->addWidget(label(tr("Sync (48 kHz)")), 2, 0);
    form->addWidget(m_offset, 2, 1);
    auto* offsetHint = label(tr("Samples. Positive selects later audio."));
    offsetHint->setWordWrap(true);
    form->addWidget(offsetHint, 2, 2, 1, 3);
    layout->addLayout(form);
    m_edited = new QCheckBox(tr("Play the edited range only"), this);
    m_edited->setObjectName(QStringLiteral("EditOnlyDefault"));
    layout->addWidget(m_edited);
    m_summary = label({});
    m_summary->setObjectName(QStringLiteral("EditSummary"));
    m_summary->setWordWrap(true);
    m_summary->setMinimumHeight(2 * fontMetrics().lineSpacing() + 12);
    layout->addWidget(m_summary);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Cancel, this);
    buttons->addButton(button(tr("Load setup…"), &EditReviewDialog::loadProfile), QDialogButtonBox::ActionRole);
    m_save = button(tr("Save setup…"), &EditReviewDialog::saveProfile);
    buttons->addButton(m_save, QDialogButtonBox::ActionRole);
    m_apply = buttons->addButton(tr("Start review"), QDialogButtonBox::AcceptRole);
    m_apply->setObjectName(QStringLiteral("EditApply"));
    m_apply->setDefault(true);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    layout->addWidget(buttons);

    connect(m_origin, &QLineEdit::textChanged, this, &EditReviewDialog::refresh);
    connect(m_rate, &QComboBox::currentIndexChanged, this, &EditReviewDialog::inspect);
    resize(670, 410);
    setProfile(profile);
}

void EditReviewDialog::setFiles(const QStringList& edls, const QString& guide)
{
    m_edls = edls;
    m_guide = guide;
    m_auto = !edls.isEmpty() && guide.isEmpty();
    if (!m_auto) m_supplied.clear();
    m_find->setEnabled(!edls.isEmpty());
    QStringList filenames;
    for (const auto& file : edls) filenames << QFileInfo(file).fileName();
    m_files->setText(filenames.isEmpty() ? tr("Select V1, V2, … together") : filenames.join(QStringLiteral("  ·  ")));
    m_files->setToolTip(edls.join(QLatin1Char('\n')));
    m_audio->setText(guide.isEmpty() ? tr("WAV → AAF mix") : QFileInfo(guide).fileName());
    m_audio->setToolTip(guide);
    inspect();
}

void EditReviewDialog::selectEdit(const QStringList& edls, const QStringList& sources)
{
    m_origin->clear();
    m_offset->setValue(0);
    m_supplied = sources;
    setFiles(edls, {});
}

void EditReviewDialog::setProfile(const EditReviewProfile& p)
{
    const QSignalBlocker blocker(m_rate);
    if (p.rate.isValid()) {
        const auto name = fpsLabel(p.rate);
        if (m_rate->findText(name) < 0) m_rate->addItem(name, QVariant::fromValue(p.rate));
        m_rate->setCurrentText(name);
    }
    m_origin->setText(p.startTC);
    m_leader->setValue(p.board);
    m_tail->setValue(p.tail);
    m_offset->setValue(p.offset48k);
    m_edited->setChecked(p.editOnly);
    setFiles(p.edls, p.guide);
}

EditReviewProfile EditReviewDialog::profile() const
{
    return {m_edls, m_guide, m_rate->currentData().value<media::FrameRate>(), m_origin->text().trimmed(),
            m_leader->value(), m_tail->value(), m_offset->value(), m_edited->isChecked()};
}

void EditReviewDialog::chooseEdls()
{
    const auto files = QFileDialog::getOpenFileNames(this, tr("Choose picture EDLs"),
        QFileInfo(m_edls.value(0, m_guide)).absolutePath(), tr("Edit decision lists (*.edl)"));
    if (files.isEmpty()) return;
    if (m_edls.isEmpty() && !m_guide.isEmpty()) setFiles(files, m_guide);
    else selectEdit(files);
}

void EditReviewDialog::chooseGuide()
{
    const auto path = QFileDialog::getOpenFileName(this, tr("Choose an audio source"),
        QFileInfo(m_guide.isEmpty() ? m_edls.value(0) : m_guide).absolutePath(),
        tr("Guide or mix (*.wav *.wave *.bwf *.aaf *.mov *.mp4 *.mxf *.mkv *.aif *.aiff *.m4a *.flac);;All files (*)"));
    if (path.isEmpty()) return;
    m_origin->clear();
    m_offset->setValue(0);
    setFiles(m_edls, path);
}

void EditReviewDialog::inspect()
{
    const auto generation = ++m_generation;
    const auto p = profile();
    m_index = {};
    m_info = {};
    m_notice.clear();
    m_pending = !m_guide.isEmpty() || !m_edls.isEmpty();
    refresh();
    if (!m_pending) return;

    // Only immutable values cross this boundary. Closing the dialog while
    // probing a long guide never leaves a worker holding a widget pointer.
    auto* watcher = new QFutureWatcher<Inspection>(this);
    connect(watcher, &QFutureWatcher<Inspection>::finished, this, [this, watcher, generation] {
        watcher->deleteLater();
        if (generation != m_generation) return;
        const auto result = watcher->result();
        m_index = result.index;
        const auto& source = result.source;
        m_guide = source.path;
        m_info = source.info;
        m_notice = source.notice;
        if (!source.timecodeSource.isEmpty())
            m_notice = tr("Start TC from %1. Check that both files use the same edit.")
                .arg(QFileInfo(source.timecodeSource).fileName());
        QString name = QFileInfo(m_guide).fileName();
        if (!name.isEmpty()) {
            const auto suffix = QFileInfo(name).suffix().toLower();
            if (suffix == QLatin1String("aaf"))
                name = tr("AAF mix  ·  %1").arg(name);
            else if (suffix == QLatin1String("wav") || suffix == QLatin1String("wave") || suffix == QLatin1String("bwf"))
                name = QStringLiteral("WAVE  ·  ") + name;
            if (m_auto) name = tr("Auto  ·  %1").arg(name);
        }
        m_audio->setText(name.isEmpty() ? tr("WAV → AAF mix") : name);
        m_audio->setToolTip(m_guide);
        m_pending = false;
        if (m_origin->text().trimmed().isEmpty()) m_origin->setText(m_info.timecode);
        refresh();
    });
    QPromise<Inspection> promise;
    watcher->setFuture(promise.future());
    QThreadPool::globalInstance()->start([p, automatic = m_auto, supplied = m_supplied,
                                          promise = std::move(promise)]() mutable {
        promise.start();
        Inspection result;
        if (!p.edls.isEmpty()) result.index = timeline::EditReview::read(p.edls, p.rate);
        if (automatic) {
            result.source = media::EditAudioSelection::discover(p.edls, supplied);
        } else if (!p.guide.isEmpty()) {
            result.source.path = p.guide;
            result.source.info = media::EditAudioInfo::probe(p.guide);
        }
        promise.addResult(result);
        promise.finish();
    });
}

void EditReviewDialog::refresh()
{
    const auto p = profile();
    QString error;
    if (m_pending) error = tr("Checking edit and audio…");
    else if (!m_index.error().isEmpty()) error = m_index.error();
    else if (!m_info.error.isEmpty()) error = m_info.error;
    else if (p.edls.isEmpty() || p.guide.isEmpty()) error = tr("Choose the EDLs and one audio source.");
    else if (timeline::timecode::toFrame(p.startTC, p.rate) < 0)
        error = tr("Enter the source start timecode in the EDL clock (NDF).");
    const bool ready = error.isEmpty();
    m_apply->setEnabled(ready);
    m_save->setEnabled(ready);
    m_embedded->setEnabled(!m_info.timecode.isEmpty());
    m_embedded->setToolTip(m_info.timecode);
    auto summary = ready ? tr("%1 cut occurrences  ·  TC %2  ·  NDF").arg(m_index.count()).arg(p.startTC) : error;
    if (ready && !m_notice.isEmpty() && (m_info.timecode.isEmpty() || p.startTC == m_info.timecode))
        summary += QLatin1Char('\n') + m_notice;
    if (ready && m_info.pictureRate.isValid()
        && std::abs(m_info.pictureRate.toDouble() - p.rate.toDouble()) > 0.001)
        summary += QLatin1Char('\n') + tr("Guide is %1 fps. Verify the selected edit rate.").arg(fpsLabel(m_info.pictureRate));
    m_summary->setText(summary);
}

void EditReviewDialog::loadProfile()
{
    const auto path = QFileDialog::getOpenFileName(this, tr("Load setup"), {}, tr("Edit audio setup (*.atkmix)"));
    if (path.isEmpty()) return;
    loadFile(path);
}

void EditReviewDialog::loadFile(const QString& path)
{
    QFile file(path);
    if (file.open(QIODevice::ReadOnly)) {
        if (const auto p = EditReviewProfile::parse(file.read(maxProfileSize + 1))) {
            setProfile(*p);
            return;
        }
    }
    QMessageBox::warning(this, windowTitle(), tr("Invalid edit audio setup."));
}

void EditReviewDialog::saveProfile()
{
    auto path = QFileDialog::getSaveFileName(this, tr("Save setup"), {}, tr("Edit audio setup (*.atkmix)"));
    if (path.isEmpty()) return;
    if (!path.endsWith(QStringLiteral(".atkmix"), Qt::CaseInsensitive)) path += QStringLiteral(".atkmix");
    QSaveFile file(path);
    const auto bytes = profile().serialize();
    if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit())
        QMessageBox::warning(this, windowTitle(), file.errorString());
}

} // namespace atk::ui
