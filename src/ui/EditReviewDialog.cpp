#include "ui/EditReviewDialog.h"

#include "timeline/Timecode.h"
#include "media/MediaDecoder.h"
#include "media/EditAudioSync.h"
#include "media/EditAudioProbe.h"
#include "ui/Theme.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPromise>
#include <QPushButton>
#include <QSaveFile>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QThread>
#include <QVBoxLayout>

#include <cmath>

namespace atk::ui {
namespace {

constexpr auto maxProfileSize = 128 * 1024;
constexpr auto maxOffset = 480000;

QString fpsLabel(media::FrameRate rate)
{
    const auto label = QString::number(rate.toDouble(), 'g', 6);
    return rate.denominator == 1 ? label
        : QStringLiteral("%1  (%2/%3)").arg(label).arg(rate.numerator).arg(rate.denominator);
}

} // namespace

struct EditReviewDialog::Inspector final : QObject {
    media::EditAudioProbe cache;
    QStringList edls;
};

struct EditReviewDialog::Inspection {
    timeline::EditReview index;
    media::EditAudioSelection source;
    media::EditAudioSync timing;
    ReferenceInfo reference;
};

EditReviewProfile EditReviewProfile::fromSequence(const timeline::ReviewSequence& s)
{
    return {s.edls, s.mix, s.rate(), s.mix.isEmpty() ? QString() : timeline::timecode::fromFrame(s.mixStart, s.rate()),
            s.board, s.tail, s.mix.isEmpty() ? 0 : s.offset48k, true, s.otherAudio};
}

bool EditReviewProfile::switchAudio(const QString& path)
{
    const auto start = timeline::timecode::toFrame(startTC, rate);
    if (guide.isEmpty() || path == guide || !otherAudio.contains(path) || start < 0) return false;
    const auto chosen = otherAudio.take(path);
    otherAudio.insert(guide, {start, offset48k});
    guide = path;
    startTC = timeline::timecode::fromFrame(chosen.start, rate);
    offset48k = chosen.offset48k;
    return true;
}

QByteArray EditReviewProfile::serialize() const
{
    QJsonArray audio;
    for (auto it = otherAudio.cbegin(); it != otherAudio.cend(); ++it)
        audio.append(QJsonArray{it.key(), it->start, it->offset48k});
    QJsonObject json{
        {QStringLiteral("version"), 1}, {QStringLiteral("edls"), QJsonArray::fromStringList(edls)},
        {QStringLiteral("guide"), guide}, {QStringLiteral("numerator"), rate.numerator},
        {QStringLiteral("denominator"), rate.denominator}, {QStringLiteral("startTC"), startTC},
        {QStringLiteral("board"), board}, {QStringLiteral("tail"), tail},
        {QStringLiteral("offset48k"), offset48k}, {QStringLiteral("editOnly"), editOnly}
    };
    if (!audio.isEmpty()) json.insert(QStringLiteral("otherAudio"), audio);
    return QJsonDocument(json).toJson();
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
    const auto audio = obj.value(QStringLiteral("otherAudio")).toArray();
    if (audio.size() > 64) return {};
    for (const auto& value : audio) {
        const auto item = value.toArray();
        const auto path = item.at(0).toString();
        const auto frame = item.at(1).toInteger(-1);
        const auto offset = item.at(2).toInt(maxOffset + 1);
        if (item.size() != 3 || !QFileInfo(path).isAbsolute() || path == p.guide || p.otherAudio.contains(path)
            || frame < 0 || frame > 2'000'000'000 || offset < -maxOffset || offset > maxOffset) return {};
        p.otherAudio.insert(path, {frame, offset});
    }
    return p;
}

EditReviewDialog::EditReviewDialog(const EditReviewProfile& profile, QWidget* parent,
                                   bool sequence, const timeline::ReviewSequence* existing)
    : QDialog(parent)
{
    setObjectName(QStringLiteral("EditReviewDialog"));
    setWindowTitle(sequence ? tr("Sequence Review") : tr("Edit Audio Review"));
    if (existing) m_savedEdit = *existing;
    setWindowFlag(Qt::WindowContextHelpButtonHint, false);
    setWindowModality(Qt::WindowModal);
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(20, 18, 20, 16);
    layout->setSpacing(sequence ? 11 : 14);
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
    auto* description = label(sequence
        ? tr("Select the picture EDLs together. The optional reference movie fills in shots without a take. Without it, the player shows the shot number and duration.")
        : tr("Choose picture EDLs from the same edit. Listen to the embedded AAF mix or choose a WAVE from Audio source."));
    description->setWordWrap(true);
    layout->addWidget(description);
    auto* files = new QGridLayout;
    files->setHorizontalSpacing(12);
    files->setVerticalSpacing(8);
    files->setColumnStretch(1, 1);
    files->addWidget(label(tr("Picture EDLs")), 0, 0);
    files->addWidget(label(tr("Audio source")), 1, 0);
    m_files = label({});
    m_files->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    m_files->setWordWrap(true);
    m_audio = new QComboBox(this);
    m_audio->setObjectName(QStringLiteral("EditAudioSource"));
    m_audio->setAccessibleName(tr("Audio source"));
    m_audio->setPlaceholderText(tr("Choose an audio source"));
    m_audio->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    m_audio->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    connect(m_audio, &QComboBox::activated, this, [this](int row) {
        if (row >= 0) selectAudio(m_audio->itemData(row).toString());
    });
    files->addWidget(m_files, 0, 1, 1, 2);
    files->addWidget(m_audio, 1, 1);
    auto* choose = button(tr("Select EDLs…"), &EditReviewDialog::chooseEdls);
    choose->setObjectName(QStringLiteral("EditChooseEdls"));
    files->addWidget(choose, 0, 3);
    m_find = button(tr("Auto"), [this] {
        const auto p = this->profile();
        const auto tc = timeline::timecode::toFrame(p.startTC, p.rate);
        if (!m_pending && !m_guide.isEmpty() && tc >= 0 && m_otherAudio.size() < 64)
            m_otherAudio.insert(m_guide, {tc, p.offset48k});
        m_supplied.clear();
        m_guide.clear();
        setTiming({}, 0, true);
        inspect(true);
    });
    m_find->setObjectName(QStringLiteral("EditFindAudio"));
    files->addWidget(m_find, 1, 2);
    auto* audio = button(tr("Select audio…"), &EditReviewDialog::chooseGuide);
    audio->setObjectName(QStringLiteral("EditChooseAudio"));
    files->addWidget(audio, 1, 3);
    if (sequence) {
        m_reference = new QLineEdit(this);
        m_reference->setObjectName(QStringLiteral("SequenceReference"));
        m_reference->setAccessibleName(tr("Reference"));
        m_reference->setPlaceholderText(tr("Full edit from the same version (optional)"));
        m_reference->setReadOnly(true);
        m_referenceTC = new QLineEdit(this);
        m_referenceTC->setObjectName(QStringLiteral("SequenceReferenceTC"));
        m_referenceTC->setAccessibleName(tr("Reference TC"));
        m_referenceTC->setPlaceholderText(tr("Same as mix"));
        m_referenceTC->setMaximumWidth(fontMetrics().horizontalAdvance(QStringLiteral("000:00:00:000")) + 36);
        if (existing && !existing->reference.isEmpty()) {
            m_referencePath = existing->reference;
            m_reference->setText(QFileInfo(m_referencePath).fileName());
            m_referenceTC->setText(timeline::timecode::fromFrame(existing->referenceStart, existing->rate()));
        }
        files->addWidget(label(tr("Reference")), 2, 0);
        files->addWidget(m_reference, 2, 1);
        files->addWidget(button(tr("Clear"), [this] {
            setReference({});
        }), 2, 2);
        files->addWidget(button(tr("Select movie…"), [this] {
            const auto path = QFileDialog::getOpenFileName(this, tr("Choose a reference movie"),
                QFileInfo(m_edls.value(0, m_guide)).absolutePath(),
                tr("Movies (*.mov *.mp4 *.mxf *.mkv *.avi);;All files (*)"));
            if (!path.isEmpty()) setReference(path);
        }), 2, 3);
        files->addWidget(label(tr("Reference TC")), 3, 0);
        auto* timing = new QHBoxLayout;
        timing->setSpacing(12);
        timing->addWidget(m_referenceTC);
        m_referenceStatus = label({});
        m_referenceStatus->setObjectName(QStringLiteral("SequenceReferenceStatus"));
        m_referenceStatus->setWordWrap(true);
        timing->addWidget(m_referenceStatus, 1);
        m_referenceDetails = button(tr("Show details"), &EditReviewDialog::showReferenceDetails);
        m_referenceDetails->setObjectName(QStringLiteral("SequenceReferenceDetails"));
        timing->addWidget(m_referenceDetails);
        files->addLayout(timing, 3, 1, 1, 3);
        connect(m_referenceTC, &QLineEdit::textChanged, this, &EditReviewDialog::refresh);
        connect(m_referenceTC, &QLineEdit::editingFinished, this, [this] {
            if (m_automaticTime && media::EditAudioInfo::isWave(m_guide)
                && !m_referencePath.isEmpty() && !m_pending && m_origin->text().isEmpty() && referenceStart() >= 0)
                inspect(true);
        });
    }
    layout->addLayout(files);

    auto* form = new QGridLayout;
    form->setHorizontalSpacing(12);
    form->setVerticalSpacing(8);
    m_rate = new QComboBox(this);
    m_rate->setObjectName(QStringLiteral("EditRate"));
    m_rate->setAccessibleName(tr("Edit fps"));
    for (auto r : {media::FrameRate{24000, 1001}, {24, 1}, {25, 1}, {30000, 1001}, {30, 1},
                   {48, 1}, {50, 1}, {60000, 1001}, {60, 1}})
        m_rate->addItem(fpsLabel(r), QVariant::fromValue(r));
    form->addWidget(label(tr("Edit fps")), 0, 0);
    form->addWidget(m_rate, 0, 1);
    form->addWidget(label(tr("Audio start TC")), 0, 2);
    m_origin = new QLineEdit(this);
    m_origin->setObjectName(QStringLiteral("EditOrigin"));
    m_origin->setAccessibleName(tr("Audio start TC"));
    m_origin->setMaxLength(16);
    m_origin->setMinimumWidth(fontMetrics().horizontalAdvance(QStringLiteral("000:00:00:000")) + 28);
    m_origin->setPlaceholderText(QStringLiteral("HH:MM:SS:FF"));
    form->addWidget(m_origin, 0, 3);
    m_embedded = button(tr("Auto-align"), [this] {
        setTiming({}, 0, true);
        inspect(true);
    });
    m_embedded->setObjectName(QStringLiteral("EditAlignAudio"));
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
    form->addWidget(label(tr("Slate (frames)")), 1, 0);
    m_leader->setAccessibleName(tr("Slate (frames)"));
    form->addWidget(m_leader, 1, 1);
    form->addWidget(label(tr("Tail (frames)")), 1, 2);
    m_tail->setAccessibleName(tr("Tail (frames)"));
    form->addWidget(m_tail, 1, 3);
    form->addWidget(label(tr("Sync (48 kHz)")), 2, 0);
    m_offset->setAccessibleName(tr("Sync (48 kHz)"));
    form->addWidget(m_offset, 2, 1);
    auto* offsetHint = label(tr("Samples. Positive selects later audio."));
    offsetHint->setWordWrap(true);
    form->addWidget(offsetHint, 2, 2, 1, 3);
    layout->addLayout(form);
    m_edited = new QCheckBox(tr("Play the edited range only"), this);
    m_edited->setObjectName(QStringLiteral("EditOnlyDefault"));
    layout->addWidget(m_edited);
    if (sequence) {
        m_edited->hide();
        m_silent = new QCheckBox(tr("Review without audio"), this);
        m_silent->setObjectName(QStringLiteral("SequenceSilent"));
        m_silent->setChecked(existing && existing->mix.isEmpty());
        connect(m_silent, &QCheckBox::toggled, this, &EditReviewDialog::refresh);
        layout->addWidget(m_silent);
    }
    m_summary = label({});
    m_summary->setObjectName(QStringLiteral("EditSummary"));
    m_summary->setWordWrap(true);
    m_summary->setMinimumHeight(2 * fontMetrics().lineSpacing() + 12);
    layout->addWidget(m_summary);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Cancel, this);
    buttons->addButton(button(tr("Load setup…"), &EditReviewDialog::loadProfile), QDialogButtonBox::ActionRole);
    m_save = button(tr("Save setup…"), &EditReviewDialog::saveProfile);
    buttons->addButton(m_save, QDialogButtonBox::ActionRole);
    if (!sequence) {
        auto* sequenceButton = button(tr("Set up sequence…"), [this] {
            emit sequenceRequested(this->profile());
            reject();
        });
        sequenceButton->setObjectName(QStringLiteral("SetUpSequence"));
        buttons->addButton(sequenceButton, QDialogButtonBox::ActionRole);
    } else {
        m_save->hide();
    }
    m_apply = buttons->addButton(sequence ? (existing ? tr("Apply") : tr("Create sequence")) : tr("Start review"),
                                 QDialogButtonBox::AcceptRole);
    m_apply->setObjectName(QStringLiteral("EditApply"));
    m_apply->setDefault(true);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    layout->addWidget(buttons);

    if (sequence) {
        connect(m_leader, &QSpinBox::valueChanged, this, &EditReviewDialog::refresh);
        connect(m_tail, &QSpinBox::valueChanged, this, &EditReviewDialog::refresh);
    }
    const auto manual = [this] {
        m_automaticTime = false;
        m_notice.clear();
        refresh();
    };
    connect(m_origin, &QLineEdit::textChanged, this, manual);
    connect(m_offset, &QSpinBox::valueChanged, this, manual);
    connect(m_rate, &QComboBox::currentIndexChanged, this, [this] {
        m_otherAudio.clear();
        if (m_automaticTime) setTiming({}, 0, true);
        inspect();
    });
    resize(sequence ? 740 : 690, sequence ? 504 : 410);
    setProfile(profile);
}

EditReviewDialog::~EditReviewDialog()
{
    m_inspection.cancel();
    if (m_inspectionThread) m_inspectionThread->quit();
}

void EditReviewDialog::setTiming(const QString& tc, int offset, bool automatic)
{
    const QSignalBlocker origin(m_origin), samples(m_offset);
    m_origin->setText(tc);
    m_offset->setValue(offset);
    m_automaticTime = automatic;
}

void EditReviewDialog::setCandidates(const QStringList& paths)
{
    m_candidates = paths + m_candidates + m_otherAudio.keys();
    if (!m_guide.isEmpty()) m_candidates << m_guide;
    m_candidates.removeDuplicates();
    const QSignalBlocker block(m_audio);
    m_audio->clear();
    QHash<QString, int> counts;
    for (const auto& file : std::as_const(m_candidates)) ++counts[QFileInfo(file).fileName().toCaseFolded()];
    for (const auto& file : std::as_const(m_candidates)) {
        const QFileInfo info(file);
        QString name = info.fileName();
        if (counts.value(name.toCaseFolded()) > 1) name += QStringLiteral("  ·  ") + info.absolutePath();
        if (info.suffix().compare(QStringLiteral("aaf"), Qt::CaseInsensitive) == 0)
            name = tr("AAF mix  ·  %1").arg(name);
        m_audio->addItem(name, file);
        m_audio->setItemData(m_audio->count() - 1, file, Qt::ToolTipRole);
    }
    m_audio->setCurrentIndex(m_audio->findData(m_guide));
    m_audio->setToolTip(m_guide);
    m_audio->setEnabled(!m_candidates.isEmpty());
}

void EditReviewDialog::setFiles(const QStringList& edls, const QString& guide)
{
    m_edls = edls;
    m_guide = guide;
    m_candidates.clear();
    setCandidates(m_supplied);
    m_find->setEnabled(!edls.isEmpty());
    QStringList filenames;
    for (const auto& file : edls) filenames << QFileInfo(file).fileName();
    m_files->setText(filenames.isEmpty() ? tr("Select V1, V2, … together") : filenames.join(QStringLiteral("  ·  ")));
    m_files->setToolTip(edls.join(QLatin1Char('\n')));
    inspect();
}

void EditReviewDialog::selectEdit(const QStringList& edls, const QStringList& sources)
{
    setTiming({}, 0, true);
    m_otherAudio.clear();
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
    m_supplied.clear();
    m_otherAudio = p.otherAudio;
    if (p.guide.endsWith(QStringLiteral(".aaf"), Qt::CaseInsensitive)) m_supplied << p.guide;
    else for (const auto& path : p.otherAudio.keys())
        if (path.endsWith(QStringLiteral(".aaf"), Qt::CaseInsensitive)) m_supplied << path;
    setTiming(p.startTC, p.offset48k, p.startTC.isEmpty());
    m_leader->setValue(p.board);
    m_tail->setValue(p.tail);
    m_edited->setChecked(p.editOnly);
    setFiles(p.edls, p.guide);
}

EditReviewProfile EditReviewDialog::profile() const
{
    return {m_edls, m_guide, m_rate->currentData().value<media::FrameRate>(), m_origin->text().trimmed(),
            m_leader->value(), m_tail->value(), m_offset->value(), m_edited->isChecked(), m_otherAudio};
}

void EditReviewDialog::setReference(const QString& path)
{
    if (!m_reference) return;
    m_referencePath = path;
    m_reference->setText(QFileInfo(path).fileName());
    m_referenceTC->clear();
    inspect();
}

QString EditReviewDialog::referencePath() const
{
    return m_referencePath;
}

qint64 EditReviewDialog::referenceStart() const
{
    const auto p = profile();
    if (m_referenceTC && !m_referenceTC->text().trimmed().isEmpty())
        return timeline::timecode::toFrame(m_referenceTC->text().trimmed(), p.rate);
    if (!m_referenceInfo.embeddedTC.isEmpty())
        return timeline::timecode::toFrame(m_referenceInfo.embeddedTC, p.rate);
    if (silent() && m_referenceInfo.edit.length() > 0) return m_referenceInfo.edit.first;
    return timeline::timecode::toFrame(p.startTC, p.rate);
}

bool EditReviewDialog::silent() const
{
    return m_silent && m_silent->isChecked();
}

void EditReviewDialog::chooseEdls()
{
    const auto files = QFileDialog::getOpenFileNames(this, tr("Choose picture EDLs"),
        QFileInfo(m_edls.value(0, m_guide)).absolutePath(), tr("Edit decision lists (*.edl)"));
    if (files.isEmpty()) return;
    m_savedEdit.edls.clear();
    if (m_edls.isEmpty() && !m_guide.isEmpty()) setFiles(files, m_guide);
    else selectEdit(files);
}

void EditReviewDialog::chooseGuide()
{
    const auto path = QFileDialog::getOpenFileName(this, tr("Choose an audio source"),
        QFileInfo(m_guide.isEmpty() ? m_edls.value(0) : m_guide).absolutePath(),
        tr("Guide or mix (*.wav *.wave *.bwf *.aaf *.mov *.mp4 *.mxf *.mkv *.aif *.aiff *.m4a *.flac);;All files (*)"));
    if (!path.isEmpty()) selectAudio(path);
}

void EditReviewDialog::selectAudio(const QString& path)
{
    if (path.isEmpty()) return;
    const auto p = profile();
    // A change of sound must not move an untimed reference movie.
    if (m_referenceTC && !m_referencePath.isEmpty() && m_referenceTC->text().isEmpty() && referenceStart() >= 0)
        m_referenceTC->setText(timeline::timecode::fromFrame(referenceStart(), p.rate));
    if (m_silent) m_silent->setChecked(false);
    if (path == m_guide) return;
    const bool known = m_otherAudio.contains(path);
    const auto timing = m_otherAudio.take(path);
    const auto start = timeline::timecode::toFrame(p.startTC, p.rate);
    if (!m_pending && !m_guide.isEmpty() && m_info.error.isEmpty() && start >= 0 && m_otherAudio.size() < 64)
        m_otherAudio.insert(m_guide, {start, p.offset48k});
    if (path.endsWith(QStringLiteral(".aaf"), Qt::CaseInsensitive)) m_supplied = {path};
    m_guide = path;
    setTiming(known ? timeline::timecode::fromFrame(timing.start, p.rate) : QString(), timing.offset48k, !known);
    setCandidates({});
    inspect(true);
}

void EditReviewDialog::inspect(bool audioOnly)
{
    m_inspection.cancel();
    const auto generation = ++m_generation;
    const auto p = profile();
    audioOnly = audioOnly && !m_pending && m_index.count() && m_index.rate() == p.rate;
    if (!audioOnly) {
        m_index = {};
        m_referenceInfo = {};
    }
    m_info = {};
    m_notice.clear();
    m_pending = !m_guide.isEmpty() || !m_edls.isEmpty() || !referencePath().isEmpty();
    refresh();
    if (!m_pending) return;

    // Only immutable values cross this boundary. Closing the dialog while
    // probing a long guide never leaves a worker holding a widget pointer.
    auto* watcher = new QFutureWatcher<Inspection>(this);
    connect(watcher, &QFutureWatcher<Inspection>::finished, this, [this, watcher, generation] {
        watcher->deleteLater();
        if (generation != m_generation || watcher->isCanceled()) return;
        const auto result = watcher->result();
        m_index = result.index;
        m_referenceInfo = result.reference;
        if (m_referenceTC && m_referenceTC->text().trimmed().isEmpty())
            m_referenceTC->setText(m_referenceInfo.embeddedTC);
        const auto& source = result.source;
        m_guide = source.path;
        m_info = source.info;
        if (m_otherAudio.contains(m_guide)) {
            const auto timing = m_otherAudio.take(m_guide);
            if (m_automaticTime)
                setTiming(timeline::timecode::fromFrame(timing.start, m_index.rate()), timing.offset48k, false);
        }
        setCandidates(source.candidates);
        m_pending = false;
        if (m_automaticTime) {
            using Sync = media::EditAudioSync;
            const auto& timing = result.timing;
            const auto rate = m_rate->currentData().value<media::FrameRate>();
            if (timing.check == Sync::Check::Conflict) {
                setTiming({}, 0, true);
                m_notice = tr("The waveform disagrees with the timing. Check the edit and enter the audio start TC.");
            } else if (timing.startFrame >= 0) {
                setTiming(timeline::timecode::fromFrame(timing.startFrame, rate), timing.offset48k, true);
                QStringList notes;
                if (timing.origin == Sync::Origin::Broadcast) notes << tr("WAVE timestamp (BWF)");
                if (timing.origin == Sync::Origin::Edl) notes << tr("EDL audio placement");
                if (timing.syncPop) notes << tr("Sync pop detected");
                if (timing.check == Sync::Check::Confirmed) notes << tr("Waveform matched");
                else if (timing.check == Sync::Check::Inconclusive) notes << tr("Waveform not confirmed");
                m_notice = notes.join(QStringLiteral("  ·  "));
            } else {
                setTiming(m_info.timecode, 0, true);
                if (media::EditAudioInfo::isWave(m_guide) && m_info.timecode.isEmpty())
                    m_notice = tr("Could not align this WAVE. Choose the matching AAF or enter the audio start TC.");
            }
        }
        m_summary->setToolTip(result.timing.reference);
        refresh();
    });
    QPromise<Inspection> promise;
    m_inspection = promise.future();
    watcher->setFuture(promise.future());
    const bool useSaved = !p.edls.isEmpty() && p.edls == m_savedEdit.edls && p.rate == m_savedEdit.rate();
    const auto stored = audioOnly ? m_index : useSaved ? m_savedEdit.index : timeline::EditReview{};
    const auto movieTC = m_referenceTC ? m_referenceTC->text().trimmed() : QString();
    // Reopening compound storage for every stem can dwarf the actual
    // comparison on a remote drive. Give this dialog a single owner for
    // its readers. On close, running I/O can unwind without blocking the UI.
    if (!m_inspectionThread) {
        auto* thread = new QThread;
        m_inspectionThread = thread;
        m_inspector = new Inspector;
        m_inspector->moveToThread(thread);
        connect(thread, &QThread::finished, m_inspector, &QObject::deleteLater);
        connect(thread, &QThread::finished, thread, &QObject::deleteLater);
        connect(qApp, &QCoreApplication::aboutToQuit, thread, [thread] {
            thread->quit();
            thread->wait();
        });
        thread->start();
    }
    QMetaObject::invokeMethod(m_inspector, [worker = m_inspector, p, automatic = m_automaticTime, supplied = m_supplied,
                                            stored, audioOnly, cached = m_referenceInfo,
                                            reference = referencePath(), movieTC,
                                            promise = std::move(promise)]() mutable {
        promise.start();
        if (promise.isCanceled()) { promise.finish(); return; }
        if (worker->edls != p.edls) {
            worker->cache.clear();
            worker->edls = p.edls;
        }
        Inspection result;
        if (stored.count()) result.index = stored;
        else if (!p.edls.isEmpty()) result.index = timeline::EditReview::read(p.edls, p.rate);
        if (audioOnly) result.reference = cached;
        else if (!reference.isEmpty() && !promise.isCanceled()) {
            const auto meta = media::MediaDecoder::probeReferenceMovie(reference);
            auto& info = result.reference;
            if (!meta.hasVideo) {
                info.error = tr("Cannot open the reference movie. Choose another file or clear it.");
            } else if (!timeline::ReviewSequence::acceptsReference(meta, p.rate)) {
                info.error = tr("Choose a constant-rate reference movie matching the EDL rate.");
            } else {
                info.embeddedTC = meta.startTimecode;
                info.frames = meta.frameCount;
                info.exact = meta.hasExactFrameCount();
                info.edit.build(result.index);
            }
        }
        if (!promise.isCanceled()) {
            result.source = media::EditAudioSelection::discover(p.edls, supplied, p.guide, &worker->cache);
            if (automatic && media::EditAudioInfo::isWave(result.source.path)) {
                const auto known = p.otherAudio.constFind(result.source.aaf);
                if (known != p.otherAudio.cend()) {
                    result.source.aafStart = known->start;
                    result.source.aafOffset48k = known->offset48k;
                }
                const auto start = timeline::timecode::toFrame(
                    movieTC.isEmpty() ? result.reference.embeddedTC : movieTC, p.rate);
                result.timing = media::EditAudioSync::align(result.source, result.index,
                    result.reference.error.isEmpty() ? reference : QString(), start,
                    [&promise] { return promise.isCanceled(); }, &worker->cache);
            }
            promise.addResult(result);
        }
        promise.finish();
    }, Qt::QueuedConnection);
}

const timeline::ReviewSequence& EditReviewDialog::referenceEdit() const
{
    // Match configureSequence(): a retained manual trim can cover the end
    // of an older shot on a lower track. A new edit drops those assignments.
    if (m_savedEdit.canKeepAssignments(m_index, m_leader->value(), m_tail->value())) return m_savedEdit;
    return m_referenceInfo.edit;
}

bool EditReviewDialog::refreshReference()
{
    if (!m_reference) return true;
    const bool selected = !referencePath().isEmpty();
    m_reference->setToolTip(referencePath());
    const auto& info = m_referenceInfo;
    const auto& edit = referenceEdit();
    const auto start = referenceStart();
    const auto rate = m_rate->currentData().value<media::FrameRate>();
    m_referenceTC->setEnabled(selected);
    m_referenceTC->setPlaceholderText(selected && start >= 0 ? timeline::timecode::fromFrame(start, rate)
        : silent() ? tr("First edit") : tr("Same as mix"));
    m_referenceDetails->hide();
    if (!selected || m_pending) {
        m_referenceStatus->clear();
        return true;
    }

    const auto show = [this](const QString& message, const QColor& color, bool valid) {
        m_referenceStatus->setStyleSheet(QStringLiteral("color: %1;").arg(color.name()));
        m_referenceStatus->setText(message);
        return valid;
    };
    const auto error = theme::statusNeedsChanges().lighter(120);
    if (!info.error.isEmpty()) return show(info.error, error, false);
    if (edit.length() < 1) {
        m_referenceStatus->clear(); // EDL errors are shown in the main summary.
        return false;
    }
    if (start < 0)
        return show(tr("Enter the reference start TC in the EDL clock (NDF)."), error, false);

    QStringList warnings;
    if (info.embeddedTC.isEmpty())
        warnings << tr("No embedded TC. Check the start TC.");
    const auto coverage = edit.referenceCoverage(start, info.frames);
    m_referenceDetails->setVisible(!coverage.gaps.isEmpty());
    if (start >= edit.end || (info.frames > 0 && !edit.visibleCuts.isEmpty() && !coverage.overlaps))
        return show(tr("No shots overlap the reference movie. Check the start TC or select another movie."),
                    error, false);
    if (info.frames <= 0 || edit.visibleCuts.isEmpty()) {
        warnings << tr("Cannot verify the shot range. Check the movie.");
    } else {
        if (coverage.affected)
            warnings << tr("%1 of %2 shots extend beyond the reference movie.")
                            .arg(coverage.affected).arg(edit.visibleCuts.size());
        if (!info.exact)
            warnings << tr("The movie length is an estimate.");
    }
    if (!warnings.isEmpty()) return show(warnings.join(QLatin1Char(' ')), theme::currentFrameNumber(), true);
    return show(tr("The reference movie covers all %1 shots.").arg(edit.visibleCuts.size()),
                theme::statusApproved().lighter(125), true);
}

void EditReviewDialog::showReferenceDetails()
{
    const auto& info = m_referenceInfo;
    const auto& edit = referenceEdit();
    const auto start = referenceStart();
    const auto coverage = edit.referenceCoverage(start, info.frames);
    if (coverage.gaps.isEmpty()) return;
    auto* dialog = new QDialog(this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setWindowTitle(tr("Shots outside the reference movie"));
    auto* layout = new QVBoxLayout(dialog);
    const auto tc = [&edit](qint64 frame) { return timeline::timecode::fromFrame(frame, edit.rate()); };
    QString range = tr("Reference movie  %1 – %2").arg(tc(start), tc(coverage.end));
    if (!info.exact) range += QLatin1Char(' ') + tr("The movie length is an estimate.");
    auto* title = new QLabel(range + QLatin1Char('\n') + tr("Missing intervals in edit order. OUT is exclusive."), dialog);
    title->setWordWrap(true);
    layout->addWidget(title);
    auto* list = new QPlainTextEdit(dialog);
    list->setReadOnly(true);
    list->setAccessibleName(dialog->windowTitle());
    QStringList rows;
    for (const auto& gap : coverage.gaps) {
        rows << tr("%1    %2 – %3    %4 frames")
                    .arg(edit.cuts.at(gap.cut).label(), tc(gap.in), tc(gap.out)).arg(gap.out - gap.in);
    }
    list->setPlainText(rows.join(QLatin1Char('\n')));
    layout->addWidget(list);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close, dialog);
    connect(buttons, &QDialogButtonBox::rejected, dialog, &QDialog::reject);
    layout->addWidget(buttons);
    dialog->resize(560, 340);
    dialog->open();
}

void EditReviewDialog::refresh()
{
    const auto p = profile();
    QString error;
    if (m_pending) error = tr("Checking edit and audio…");
    else if (!m_index.error().isEmpty()) error = m_index.error();
    else if (m_reference && p.edls.isEmpty()) error = tr("Choose the picture EDLs.");
    else if (!silent() && !m_info.error.isEmpty()) error = m_info.error;
    else if (!silent() && (p.edls.isEmpty() || p.guide.isEmpty())) error = tr("Choose the EDLs and one audio source.");
    else if (!silent() && timeline::timecode::toFrame(p.startTC, p.rate) < 0)
        error = m_notice.isEmpty() ? tr("Enter the source start timecode in the EDL clock (NDF).") : m_notice;
    const bool referenceReady = refreshReference();
    const bool ready = error.isEmpty();
    m_apply->setEnabled(ready && referenceReady);
    m_save->setEnabled(ready && !silent());
    m_embedded->setEnabled(!m_pending && (!m_info.timecode.isEmpty() || media::EditAudioInfo::isWave(p.guide)));
    m_embedded->setToolTip(tr("Recalculate the audio start TC and sync adjustment for this source."));
    auto summary = ready ? tr("%1 cut occurrences  ·  TC %2  ·  NDF").arg(m_index.count()).arg(p.startTC) : error;
    if (ready && m_silent) {
        summary = silent() ? tr("%1 picture EDLs  ·  No audio").arg(p.edls.size())
                           : tr("%1 picture EDLs  ·  Mix TC %2  ·  NDF").arg(p.edls.size()).arg(p.startTC);
    }
    if (ready && !silent() && !m_notice.isEmpty())
        summary += QLatin1Char('\n') + m_notice;
    if (ready && !silent() && m_info.pictureRate.isValid()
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
