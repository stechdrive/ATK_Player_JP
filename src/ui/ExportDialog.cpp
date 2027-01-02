#include "ui/ExportDialog.h"

#include <QCoreApplication>
#include "ui/BurnInOptionsWidget.h"
#include "ui/ReviewAuthorPicker.h"
#include "ui/ExportUi.h"
#include "export/FFmpegExporter.h"
#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSlider>
#include <QSpinBox>
#include <QVBoxLayout>

namespace atk::ui {
namespace {
QString modeName(playback::CompareLayout mode)
{
    switch (mode) {
    case playback::CompareLayout::SideBySide: return QCoreApplication::translate("ExportDialog", "Side by Side");
    case playback::CompareLayout::Stacked: return QCoreApplication::translate("ExportDialog", "Stacked");
    case playback::CompareLayout::Wipe: return QCoreApplication::translate("ExportDialog", "Wipe");
    case playback::CompareLayout::Blend: return QCoreApplication::translate("ExportDialog", "Blend");
    case playback::CompareLayout::Difference: return QCoreApplication::translate("ExportDialog", "Difference");
    }
    return {};
}
}

static ReviewAuthorPicker* reviewerOptions(QVBoxLayout* card, QWidget* parent, const exporter::ExportSpec& spec)
{
    if (spec.comparison || spec.annotations.isEmpty()) return nullptr;
    annotation::AuthorCounts authors;
    annotation::countAuthors(authors, spec.annotations);
    auto* picker = new ReviewAuthorPicker(authors, parent);
    exportui::addRow(card, parent, ExportDialog::tr("Reviewers"), picker);
    return picker;
}

bool ExportDialog::chooseImageOptions(QWidget* parent, const QString& title, exporter::ExportSpec& spec,
                                      const annotation::AuthorFilter& visible)
{
    using exporter::ImageFormat;
    const bool sequence = spec.kind == exporter::ExportKind::ImageSequence;
    QDialog dialog(parent);
    dialog.setObjectName(QStringLiteral("ImageExportDialog"));
    dialog.setWindowTitle(title);
    dialog.setStyleSheet(exportui::styleSheet());
    dialog.setMinimumWidth(520);
    auto* root = new QVBoxLayout(&dialog);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);
    auto* summary = exportui::addHeader(root, &dialog,
        sequence ? tr("Seq.") : exporter::imageExtension(spec.imageFormat).toUpper(),
        title, QDir::toNativeSeparators(spec.outputPath));
    summary->setTextFormat(Qt::PlainText);
    auto* body = exportui::addBody(root);
    // Keep the existing PNG folder and allow both formats side by side.
    const auto destination = [sequence, path = spec.outputPath](ImageFormat format) {
        return sequence && format == ImageFormat::Jpeg ? path + QStringLiteral("_jpg") : path;
    };
    QComboBox* formats = nullptr;
    QSpinBox* quality = nullptr;
    if (sequence || spec.imageFormat == ImageFormat::Jpeg) {
        auto* output = exportui::addCard(body, &dialog, tr("Output"));
        if (sequence) {
            formats = new QComboBox(&dialog);
            formats->setObjectName(QStringLiteral("ImageExportFormat"));
            formats->setAccessibleName(tr("Image format"));
            formats->addItem(QStringLiteral("PNG"), int(ImageFormat::Png));
            formats->addItem(QStringLiteral("JPG"), int(ImageFormat::Jpeg));
            formats->setCurrentIndex(formats->findData(int(spec.imageFormat)));
            exportui::addRow(output, &dialog, tr("Image format"), formats, 0);
        }

        auto* qualityRow = new QWidget(&dialog);
        qualityRow->setObjectName(QStringLiteral("ExportRow"));
        auto* row = new QHBoxLayout(qualityRow);
        row->setContentsMargins(0, 0, 0, 0);
        auto* label = new QLabel(tr("JPG quality"), qualityRow);
        label->setObjectName(QStringLiteral("ExportFieldLabel"));
        label->setMinimumWidth(96);
        auto* slider = new QSlider(Qt::Horizontal, qualityRow);
        slider->setObjectName(QStringLiteral("JpegQualitySlider"));
        slider->setAccessibleName(label->text());
        slider->setRange(1, 100);
        slider->setValue(spec.jpegQuality);
        quality = new QSpinBox(qualityRow);
        quality->setObjectName(QStringLiteral("JpegQuality"));
        quality->setAccessibleName(label->text());
        quality->setRange(1, 100);
        quality->setValue(spec.jpegQuality);
        label->setBuddy(quality);
        connect(slider, &QSlider::valueChanged, quality, &QSpinBox::setValue);
        connect(quality, &QSpinBox::valueChanged, slider, &QSlider::setValue);
        row->addWidget(label);
        row->addWidget(new QLabel(tr("Smaller file"), qualityRow));
        row->addWidget(slider, 1);
        row->addWidget(new QLabel(tr("Higher quality"), qualityRow));
        row->addWidget(quality);
        output->addWidget(qualityRow);

        if (formats) {
            const auto range = tr("Frames %1–%2  ·  %3 × %4\n%5")
                .arg(spec.exportStartFrame() + 1).arg(spec.exportEndFrame() + 1).arg(spec.frameCount());
            const auto updateFormat = [formats, qualityRow, summary, destination, range] {
                const auto format = ImageFormat(formats->currentData().toInt());
                qualityRow->setVisible(format == ImageFormat::Jpeg);
                summary->setText(range.arg(exporter::imageExtension(format).toUpper(),
                                           QDir::toNativeSeparators(destination(format))));
            };
            connect(formats, &QComboBox::currentIndexChanged, &dialog, updateFormat);
            updateFormat();
        }
    }

    auto* card = exportui::addCard(body, &dialog, QObject::tr("Drawings, notes and burn-ins"));
    auto* options = new BurnInOptionsWidget(&dialog);
    if (spec.comparison) options->setComparison();
    options->setOptions(spec.burnIns);
    options->setVideoOptionsVisible(false);
    card->addWidget(options);
    auto* authors = reviewerOptions(card, &dialog, spec);
    auto* start = exportui::addFooter(root, &dialog, QObject::tr("Export"));
    if (authors) {
        authors->setVisibleFilter(visible);
        connect(authors, &ReviewAuthorPicker::changed, start, [=] { start->setEnabled(authors->validSelection()); });
    }

    // adjustSize() limits windows to two thirds of the screen. At high DPI
    // this can squeeze the tracing-paper control when the quality row appears.
    const auto fitOptions = [&dialog] {
        dialog.adjustSize();
        const int height = dialog.heightForWidth(dialog.width());
        if (height > dialog.height()) dialog.resize(dialog.width(), height);
    };
    if (formats) connect(formats, &QComboBox::currentIndexChanged, &dialog, fitOptions);
    fitOptions();
    if (dialog.exec() != QDialog::Accepted) return false;
    if (formats) {
        spec.imageFormat = ImageFormat(formats->currentData().toInt());
        spec.outputPath = destination(spec.imageFormat);
    }
    if (spec.imageFormat == ImageFormat::Jpeg) spec.jpegQuality = quality->value();
    spec.burnIns = options->options();
    if (authors) spec.annotations = annotation::filterAuthors(spec.annotations, authors->filter());
    return true;
}

ExportDialog::ExportDialog(exporter::ExportSpec spec, QWidget* parent, bool sourceAOnly,
                           const QString& playbackNotice)
    : QDialog(parent), m_spec(std::move(spec))
{
    setObjectName(QStringLiteral("ExportReviewDialog"));
    setWindowTitle(tr("Export Review"));
    setStyleSheet(exportui::styleSheet());
    setMinimumWidth(560);
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);
    const QString mode = m_spec.comparison ? modeName(m_spec.layout)
        : sourceAOnly ? tr("Source A only") : tr("Single source");
    const auto title = m_spec.comparison ? tr("Export Comparison Video")
        : sourceAOnly ? tr("Export Source A with Notes") : tr("Export Review Video");
    if (m_spec.comparison || sourceAOnly) setWindowTitle(title);
    auto* summary = exportui::addHeader(root, this, QStringLiteral("MP4"), title,
        tr("Frames %1–%2 (%3 frames)  ·  %4 × %5  ·  %6")
            .arg(m_spec.sourceA.rangeStartFrame + 1).arg(m_spec.sourceA.rangeEndFrame + 1).arg(m_spec.frameCount())
            .arg(m_spec.outputSize().width()).arg(m_spec.outputSize().height()).arg(mode));
    summary->setObjectName(QStringLiteral("ExportReviewSummary"));
    if (!playbackNotice.isEmpty()) summary->setText(summary->text() + QLatin1Char('\n') + playbackNotice);
    auto* body = exportui::addBody(root);

    auto* output = exportui::addCard(body, this, tr("Output"));
    auto* where = new QWidget(this);
    where->setObjectName(QStringLiteral("ExportRow"));
    auto* whereRow = new QHBoxLayout(where);
    whereRow->setContentsMargins(0, 0, 0, 0);
    m_destination = new QLineEdit(m_spec.outputPath, where);
    m_destination->setObjectName(QStringLiteral("ExportDestination"));
    auto* browseButton = new QPushButton(tr("Browse…"), where);
    browseButton->setObjectName(QStringLiteral("ExportBrowse"));
    whereRow->addWidget(m_destination, 1);
    whereRow->addWidget(browseButton);
    exportui::addRow(output, this, tr("Save to"), where);

    // The project's save location: set once, and every export of this
    // project starts there instead of beside the project. Browse still
    // picks any file for this export alone.
    auto* remembered = new QWidget(this);
    remembered->setObjectName(QStringLiteral("ExportProjectFolderRow"));
    auto* rememberedRow = new QHBoxLayout(remembered);
    rememberedRow->setContentsMargins(0, 0, 0, 0);
    m_projectFolderLabel = new QLabel(remembered);
    m_projectFolderLabel->setObjectName(QStringLiteral("ExportProjectFolder"));
    m_projectFolderLabel->setWordWrap(true);
    m_projectFolderLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
    auto* setFolder = new QPushButton(tr("Set Save Location…"), remembered);
    setFolder->setObjectName(QStringLiteral("ExportSetProjectFolder"));
    setFolder->setToolTip(tr("Choose a folder for this project's exports. It is remembered in the "
                             "project, so you do not have to browse to it each time."));
    m_clearProjectFolder = new QPushButton(tr("Clear"), remembered);
    m_clearProjectFolder->setObjectName(QStringLiteral("ExportClearProjectFolder"));
    m_clearProjectFolder->setToolTip(tr("Forget this project's save location; exports go beside the project again"));
    rememberedRow->addWidget(m_projectFolderLabel, 1);
    rememberedRow->addWidget(setFolder);
    rememberedRow->addWidget(m_clearProjectFolder);
    exportui::addRow(output, this, tr("Project folder"), remembered);
    connect(setFolder, &QPushButton::clicked, this, &ExportDialog::chooseProjectFolder);
    connect(m_clearProjectFolder, &QPushButton::clicked, this, &ExportDialog::clearProjectFolder);
    showProjectFolder();
    exportui::addRow(output, this, tr("Format"), new QLabel(tr("MP4 · H.264 (%1)").arg(m_spec.videoEncoder), this));
    exportui::addRow(output, this, tr("Sound"), new QLabel(m_spec.audioSummary(), this));
    if (!exporter::FFmpegExporter::isSupported()) {
        auto* warning = new QLabel(tr("No compatible H.264 encoder is available in this FFmpeg build."), this);
        warning->setObjectName(QStringLiteral("ExportWarning"));
        output->addWidget(warning);
    }

    auto* burnIns = exportui::addCard(body, this, tr("Drawings, notes and burn-ins"));
    m_burnIns = new BurnInOptionsWidget(this);
    if (m_spec.comparison) m_burnIns->setComparison();
    m_burnIns->setOptions(m_spec.burnIns);
    burnIns->addWidget(m_burnIns);
    m_authors = reviewerOptions(burnIns, this, m_spec);

    // The review keeps these choices, so its next export (and the next time
    // it is opened) starts from them instead of the defaults.
    auto* keep = new QWidget(this);
    keep->setObjectName(QStringLiteral("ExportRow"));
    auto* keepRow = new QHBoxLayout(keep);
    keepRow->setContentsMargins(0, 6, 0, 0);
    m_rememberBurnIns = new QCheckBox(tr("Remember these choices for this review"), keep);
    m_rememberBurnIns->setObjectName(QStringLiteral("ExportRememberBurnIns"));
    m_rememberBurnIns->setChecked(true);
    m_rememberBurnIns->setToolTip(tr("Every export of this review or playlist starts from these choices, until "
                                     "another review or clip is opened. Saved with the project."));
    m_defaultBurnIns = new QPushButton(tr("Use Defaults"), keep);
    m_defaultBurnIns->setObjectName(QStringLiteral("ExportBurnInDefaults"));
    m_defaultBurnIns->setToolTip(tr("Use the standard choices for this export only; the review keeps its saved ones"));
    m_defaultBurnIns->setVisible(false);
    keepRow->addWidget(m_rememberBurnIns);
    keepRow->addStretch(1);
    keepRow->addWidget(m_defaultBurnIns);
    burnIns->addWidget(keep);
    m_savedBurnInsNote = new QLabel(tr("Using the choices saved with this review."), this);
    m_savedBurnInsNote->setObjectName(QStringLiteral("ExportNote"));
    m_savedBurnInsNote->setVisible(false);
    burnIns->addWidget(m_savedBurnInsNote);
    connect(m_defaultBurnIns, &QPushButton::clicked, this, [this] {
        m_burnIns->setOptions(m_spec.burnIns);
        m_defaultsForThisExport = true;
        m_savedBurnInsNote->setText(tr("Standard choices for this export only; the review keeps its saved ones."));
        m_defaultBurnIns->setVisible(false);
    });

    m_openWhenDone = new QCheckBox(tr("Open the video when it is done"), this);
    m_openWhenDone->setObjectName(QStringLiteral("ExportOpenWhenDone"));
    m_openWhenDone->setChecked(true);
    m_export = exportui::addFooter(root, this, tr("Export Video"), m_openWhenDone);
    m_export->setObjectName(QStringLiteral("ExportStart"));
    const bool supported = exporter::FFmpegExporter::isSupported();
    m_export->setEnabled(supported);
    if (m_authors) connect(m_authors, &ReviewAuthorPicker::changed, this, [this, supported] {
        m_export->setEnabled(supported && m_authors->validSelection());
    });
    connect(browseButton, &QPushButton::clicked, this, &ExportDialog::browse);
}

QString ExportDialog::destination() const
{
    QString path = m_destination->text().trimmed();
    if (!path.endsWith(QStringLiteral(".mp4"), Qt::CaseInsensitive)) path += QStringLiteral(".mp4");
    return path;
}
exporter::ExportBurnIns ExportDialog::burnIns() const { return m_burnIns->options(); }
void ExportDialog::setVisibleReviewers(const annotation::AuthorFilter& visible)
{
    if (m_authors) m_authors->setVisibleFilter(visible);
}

annotation::AuthorFilter ExportDialog::reviewers() const
{
    return m_authors ? m_authors->filter() : annotation::AuthorFilter{};
}

void ExportDialog::setSavedBurnIns(const std::optional<exporter::ExportBurnIns>& saved)
{
    m_burnIns->setOptions(saved ? *saved : m_spec.burnIns);
    m_defaultsForThisExport = false;
    m_savedBurnInsNote->setText(tr("Using the choices saved with this review."));
    m_savedBurnInsNote->setVisible(saved.has_value());
    m_defaultBurnIns->setVisible(saved.has_value());
}
bool ExportDialog::rememberBurnIns() const { return m_rememberBurnIns->isChecked(); }
void ExportDialog::setRememberBurnIns(bool remember) { m_rememberBurnIns->setChecked(remember); }
void ExportDialog::setOpenWhenDone(bool open) { m_openWhenDone->setChecked(open); }
bool ExportDialog::openWhenDone() const { return m_openWhenDone->isChecked(); }
void ExportDialog::setProjectFolder(const QString& folder, bool projectSaved)
{
    m_projectFolder = folder;
    m_projectSaved = projectSaved;
    showProjectFolder();
}

void ExportDialog::showProjectFolder()
{
    QString text;
    if (m_projectFolder.isEmpty())
        text = tr("Not set: exports go beside the project");
    else if (!QFileInfo(m_projectFolder).isDir())
        text = tr("%1 (not found)").arg(QDir::toNativeSeparators(m_projectFolder));
    else
        text = QDir::toNativeSeparators(m_projectFolder);
    if (!m_projectFolder.isEmpty() && !m_projectSaved) text += tr("\nKept once the project is saved.");
    m_projectFolderLabel->setText(text);
    m_projectFolderLabel->setToolTip(QDir::toNativeSeparators(m_projectFolder));
    m_clearProjectFolder->setVisible(!m_projectFolder.isEmpty());
}

void ExportDialog::chooseProjectFolder()
{
    const QString start = QFileInfo(m_projectFolder).isDir() ? m_projectFolder
                                                             : QFileInfo(destination()).absolutePath();
    const QString folder = QFileDialog::getExistingDirectory(this, tr("Set Save Location"), start);
    if (folder.isEmpty()) return;
    m_projectFolder = QDir::cleanPath(folder);
    // This export goes there too, under the name it already has.
    m_destination->setText(QDir(m_projectFolder).filePath(QFileInfo(destination()).fileName()));
    showProjectFolder();
    emit projectFolderChanged(m_projectFolder);
}

void ExportDialog::clearProjectFolder()
{
    m_projectFolder.clear();
    showProjectFolder();
    emit projectFolderChanged(QString());
}

void ExportDialog::browse()
{
    const QString path = QFileDialog::getSaveFileName(this, tr("Export Review"), destination(), tr("MP4 Video (*.mp4)"));
    if (!path.isEmpty()) m_destination->setText(path);
}

} // namespace atk::ui
