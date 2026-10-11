/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at workspace/LICENSE
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#pragma once
#include "../services/BenchmarkCoordinator.hpp"
#include "../services/ProfileCoordinator.hpp"
#include <QWidget>
#include <functional>
#include <map>
class QLabel;
class QPushButton;
class QProgressBar;
class QTabWidget;
namespace aime::desktop {
class BenchmarkResultsView;
class BenchmarkPage final : public QWidget {
    Q_OBJECT
    Q_DISABLE_COPY_MOVE(BenchmarkPage)
public:
    explicit BenchmarkPage(QWidget *parent = nullptr);
    void bind(BenchmarkCoordinator &coordinator, ProfileCoordinator *profiles, ControlClient &client,
        std::function<bool()> ready);
    bool hasUnsavedDraft() const noexcept;
    bool saveDraft();
    void render();
protected:
    bool eventFilter(QObject *watched, QEvent *event) override;
private:
    void reflow();
    QByteArray draft() const;
    void loadDraft();
    void begin();
    std::map<std::string, QWidget *> editors_;
    QPointer<BenchmarkCoordinator> coordinator_;
    QPointer<ProfileCoordinator> profiles_;
    QPointer<ControlClient> client_;
    std::function<bool()> ready_;
    QByteArray pending_draft_;
    QLabel *state_;
    QLabel *protection_;
    QLabel *details_;
    QLabel *message_;
    QProgressBar *progress_;
    QPushButton *start_;
    QPushButton *stop_;
    QPushButton *save_;
    QPushButton *report_;
    QPushButton *directory_;
    BenchmarkResultsView *results_;
    QTabWidget *views_;
    bool dirty_ = false;
    bool loading_ = false;
};
}
