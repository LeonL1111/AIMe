#include <QApplication>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QNetworkAccessManager>
#include <QObject>
#include <QSignalSpy>
#include <QTextStream>
#include <QtGlobal>
#include <windows.h>

class Probe final : public QObject {
    Q_OBJECT
public:
    void run() { emit ready(); }
signals:
    void ready();
};

static QString modulePath(const wchar_t *name) {
    wchar_t path[32768];
    const auto module = GetModuleHandleW(name);
    const auto length = module ? GetModuleFileNameW(module, path, 32768) : 0;
    if (length == 0 || length >= 32768)
        return {};
    return QString::fromWCharArray(path, static_cast<int>(length));
}

int main(int argc, char **argv) {
    QApplication app(argc, argv);
    Probe probe;
    QSignalSpy spy(&probe, &Probe::ready);
    probe.run();
    QLabel label(QStringLiteral("AIMe toolchain probe"));
    QNetworkAccessManager network;
    const auto crt = modulePath(L"msvcp140.dll");
    const auto core = modulePath(L"Qt6Core.dll");
    if (QString::fromLatin1(qVersion()) != QStringLiteral("6.11.3")
            || !spy.isValid() || spy.count() != 1 || label.text().isEmpty()
            || crt.isEmpty() || core.isEmpty()) {
        QTextStream(stderr) << "Toolchain runtime check failed\n";
        return 1;
    }
    const QJsonObject result{
        {QStringLiteral("qt_version"), QString::fromLatin1(qVersion())},
        {QStringLiteral("qt_core_path"), core},
        {QStringLiteral("crt_path"), crt},
        {QStringLiteral("compiler_msc_full_ver"), _MSC_FULL_VER},
        {QStringLiteral("result"), QStringLiteral("passed")}
    };
    QTextStream(stdout) << QJsonDocument(result).toJson(QJsonDocument::Compact) << '\n';
    return 0;
}

#include "main.moc"
