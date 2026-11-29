#include "io/BlenderModel.h"

#include <QFile>
#include <QFileInfo>
#include <QObject>
#include <QProcess>
#include <QTemporaryDir>

namespace mothion::io {

bool exportBlendModel(const QString &blender, const QString &blend, const QString &out, QString *error,
                      QStringList *warnings, const std::function<bool()> &cancelled)
{
    auto fail = [error](const QString &why) {
        if (error)
            *error = why;
        return false;
    };
    QTemporaryDir dir;
    const QString script = dir.filePath(QStringLiteral("export_model.py"));
    if (!dir.isValid() || !QFile::copy(QStringLiteral(":/blender/export_model.py"), script))
        return fail(QObject::tr("The export script could not be written to a temporary folder."));

    QProcess process;
    process.setProcessChannelMode(QProcess::MergedChannels);
    // (The order matters: Blender does its arguments one after the other.)
    process.start(blender, {QStringLiteral("--background"), QStringLiteral("--factory-startup"),
                            QStringLiteral("--disable-autoexec"), QFileInfo(blend).absoluteFilePath(),
                            QStringLiteral("--python-exit-code"), QStringLiteral("1"), QStringLiteral("--python"), script,
                            QStringLiteral("--"), QFileInfo(out).absoluteFilePath()});
    if (!process.waitForStarted())
        return fail(QObject::tr("Blender could not be started."));
    QByteArray output;
    while (!process.waitForFinished(50) && process.state() != QProcess::NotRunning) {
        output += process.readAll(); // taken as it comes: a full pipe would stop Blender
        if (cancelled && cancelled()) {
            process.kill();
            process.waitForFinished();
            return fail(QString());
        }
    }
    output += process.readAll();

    const QString errorTag = QStringLiteral("MOTHION ERROR: "), warningTag = QStringLiteral("MOTHION WARNING: ");
    QString why;
    for (const QString &line : QString::fromUtf8(output).split(QLatin1Char('\n'))) {
        if (line.startsWith(errorTag))
            why = line.mid(errorTag.size()).trimmed();
        else if (line.startsWith(warningTag) && warnings)
            warnings->append(QFileInfo(blend).fileName() + QStringLiteral(": ") + line.mid(warningTag.size()).trimmed());
    }
    if (!why.isEmpty())
        return fail(why);
    if (process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0 || !QFileInfo::exists(out)) {
        const QString tail = QString::fromUtf8(output.right(600)).trimmed();
        return fail(QObject::tr("Blender could not export the model.\n%1").arg(tail));
    }
    return true;
}

} // namespace mothion::io
