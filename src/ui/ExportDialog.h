#pragma once

#include "io/FrameExport.h"

#include <QDialog>

class QButtonGroup;
class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QRadioButton;
class QSpinBox;

namespace mothion::ui {

// Asks where and how to export frames as images: the file, PNG or JPEG
// (transparent background for PNG, quality for JPEG) and which frames:
// the current one, the whole scene or a range. Several frames make a
// numbered sequence (io::sequenceFileName). The choices are remembered.
class ExportDialog : public QDialog
{
    Q_OBJECT

public:
    // Frames are 0-based; `projectName` names the files the first time; `hasCompositing`: the project has a
    // compositing network, which the export can apply.
    ExportDialog(int currentFrame, int frameCount, const QString &projectName, bool hasCompositing = false,
                 QWidget *parent = nullptr);

    QString path() const;
    io::ExportOptions options() const;
    // The Timeline's From and To (0-based, both included): the frames offered. When they are not the whole scene and
    // the whole scene or some frames were chosen last, those frames are chosen.
    void setPlayRange(int first, int last);
    // The number the timeline shows for its first frame (doc::Document::firstFrameNumber()): the frames of the dialog are numbered as it
    // numbers them. Before setPlayRange().
    void setFirstNumber(int number);
    int firstFrame() const; // 0-based, inclusive
    int lastFrame() const;
    bool isSequence() const { return lastFrame() > firstFrame(); }

    void accept() override;

private:
    void browse();
    void formatChanged();
    void updateSummary();

    int m_currentFrame;
    int m_frameCount;
    int m_first = 1; // the number shown for the first frame (see setFirstNumber())
    QRadioButton *m_currentButton = nullptr;
    QRadioButton *m_sceneButton = nullptr;
    int m_sceneStart = 0; // the scene's first frame (see setPlayRange())
    QLineEdit *m_path = nullptr;
    QComboBox *m_format = nullptr;
    QCheckBox *m_transparent = nullptr;
    QCheckBox *m_compositing = nullptr;
    QSpinBox *m_quality = nullptr;
    QButtonGroup *m_range = nullptr;
    QSpinBox *m_from = nullptr;
    QSpinBox *m_to = nullptr;
    QLabel *m_summary = nullptr;
};

} // namespace mothion::ui
