#include "TrayPopup.h"
#include "DesktopController.h"

#include <QApplication>
#include <QBoxLayout>
#include <QCheckBox>
#include <QCursor>
#include <QDateTime>
#include <QGuiApplication>
#include <QHideEvent>
#include <QLabel>
#include <QMessageBox>
#include <QPointer>
#include <QProgressBar>
#include <QResizeEvent>
#include <QPushButton>
#include <QScreen>
#include <QScrollArea>
#include <QScrollBar>
#include <QShortcut>
#include <QShowEvent>
#include <QStyle>
#include <QToolButton>
#include <algorithm>

namespace {
QLabel *textLabel(const QString &text, int size, bool bold, QWidget *parent) {
    auto *label = new QLabel(text, parent);
    label->setTextFormat(Qt::PlainText);
    auto font = label->font();
    font.setPixelSize(size);
    font.setBold(bold);
    label->setFont(font);
    label->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    return label;
}

QString resetText(const QVariant &value, const QString &description = {}) {
    const auto at = QDateTime::fromString(value.toString(), Qt::ISODate);
    if (!at.isValid() || at.toSecsSinceEpoch() <= 0) return description.isEmpty() ? "Reset time unknown" : description;
    const qint64 minutes = (QDateTime::currentDateTimeUtc().secsTo(at) + 59) / 60;
    if (minutes <= 0) return "Reset due — check to update";
    if (minutes < 60) return QString("Resets in %1m").arg(minutes);
    if (minutes < 1440) return QString("Resets in %1h %2m").arg(minutes / 60).arg(minutes % 60);
    return QString("Resets in %1d %2h").arg(minutes / 1440).arg((minutes % 1440) / 60);
}

struct QuotaColors { QString surface, ink; };
QuotaColors quotaColors(int remaining) {
    if (remaining < 0) return {"#eef2f6", "#657487"};
    if (remaining <= 5) return {"#fbe7e5", "#a72f36"};
    if (remaining <= 20) return {"#fff0de", "#985612"};
    if (remaining <= 50) return {"#fbf3d6", "#826413"};
    return {"#e3f2e9", "#20704e"};
}

QString displayProvider(const QString &id, const QVariantList &catalog) {
    for (const auto &entry : catalog) {
        const auto provider = entry.toMap();
        if (provider.value("provider").toString() == id) return provider.value("displayName").toString();
    }
    if (id.isEmpty()) return "Provider";
    return id.left(1).toUpper() + id.mid(1);
}
}

class QuotaTile final : public QFrame {
public:
    QuotaTile(DesktopController &controller, const QString &provider, const QString &authFile, QWidget *parent)
        : QFrame(parent), m_controller(controller), m_provider(provider), m_authFile(authFile) {
        setFrameShape(QFrame::NoFrame);
        setProperty("quotaTile", true);
        setMinimumHeight(76);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        auto *layout = new QVBoxLayout(this);
        layout->setSizeConstraint(QLayout::SetMinimumSize);
        layout->setContentsMargins(10, 7, 10, 7);
        layout->setSpacing(3);
        auto *header = new QHBoxLayout;
        header->setSpacing(5);
        m_title = textLabel({}, 14, true, this);
        m_title->setObjectName("account-title");
        m_selected = textLabel("Selected", 10, true, this);
        m_selected->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Preferred);
        m_selected->setStyleSheet("color:#315fb2; background:transparent; border:none;");
        m_value = textLabel({}, 16, true, this);
        m_value->setObjectName("quota-value");
        m_value->setSizePolicy(QSizePolicy::Minimum, QSizePolicy::Preferred);
        m_check = new QToolButton(this);
        m_check->setObjectName("check");
        m_check->setIcon(QIcon::fromTheme("view-refresh", style()->standardIcon(QStyle::SP_BrowserReload)));
        m_check->setIconSize(QSize(14, 14));
        m_check->setFixedSize(24, 24);
        m_check->setAccessibleName("Check account");
        m_check->setToolTip("Check this account only");
        m_check->setCursor(Qt::PointingHandCursor);
        connect(m_check, &QToolButton::clicked, this, [this] { m_controller.checkCodexAuthFile(m_authFile); });
        m_ping = new QToolButton(this);
        m_ping->setObjectName("ping");
        m_ping->setIcon(style()->standardIcon(QStyle::SP_MediaPlay));
        m_ping->setIconSize(QSize(14, 14));
        m_ping->setFixedSize(24, 24);
        m_ping->setCursor(Qt::PointingHandCursor);
        connect(m_ping, &QToolButton::clicked, this, [this] {
            const auto file = m_authFile;
            const auto family = m_agyFamily;
            QPointer<DesktopController> controller(&m_controller);
            QPointer<QWidget> owner(window());
            const auto message = family.isEmpty() ?
                "Send one ephemeral ping to " + m_title->text() + "?\n\n"
                "This uses quota and may start its next usage window. No rollout is saved. The active account is not switched." :
                "Send one ping using the agy CLI's signed-in account and " +
                m_controller.antigravityWarmupState(family).value("model").toString() + "?\n\n"
                "This uses Antigravity quota. The model runs in a temporary profile with paid AI credits disabled. "
                "The agy account may differ from the dashboard's OAuth or app account.";
            const auto answer = QMessageBox::question(owner, "Send a quota-consuming ping?",
                message, QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel);
            if (!controller || answer != QMessageBox::Yes) return;
            const bool ok = family.isEmpty() ? controller->pingCodexAccount(file) : controller->pingAntigravity(family);
            if (!ok) QMessageBox::information(owner, "Ping not started", (family.isEmpty() ?
                controller->codexWarmupState(file) : controller->antigravityWarmupState(family)).value("status").toString());
        });
        m_autoPing = new QCheckBox("Auto", this);
        m_autoPing->setObjectName("auto-ping");
        m_autoPing->setCursor(Qt::PointingHandCursor);
        m_autoPing->setToolTip("Automatically send one ephemeral ping just after the known weekly reset");
        connect(m_autoPing, &QCheckBox::clicked, this, [this](bool enabled) {
            const auto file = m_authFile;
            const auto family = m_agyFamily;
            const bool morning = m_agyMorning;
            const auto time = family.isEmpty() ? QString() : m_controller.antigravityWarmupState(family).value("morningTime").toString();
            if (file.isEmpty() && family.isEmpty()) return;
            QPointer<DesktopController> controller(&m_controller);
            QPointer<QCheckBox> checkbox(m_autoPing);
            QPointer<QWidget> owner(window());
            if (enabled) {
                const auto message = family.isEmpty() ? "Automatically send one ephemeral ping to " + m_title->text() +
                    " shortly after each known weekly reset?\n\n"
                    "This consumes quota and starts the next usage window. No rollout is saved, "
                    "and an uncertain or failed attempt is not automatically retried." : morning ?
                    "Send one daily ping to the " + AntigravityWarmup::familyLabel(family) +
                    " pool at " + time + " local time, using the agy CLI account?\n\n"
                    "Targets a reset about five hours later. Skips an already-running five-hour window, "
                    "unknown or exhausted quota, and sends at most once per day. No catch-up more than ten minutes late. "
                    "Uses quota, with paid AI credits disabled. Weekly Auto is separate." :
                    "Automatically ping the " + AntigravityWarmup::familyLabel(family) +
                    " pool after its weekly reset, using the agy CLI's signed-in account?\n\n"
                    "Checks quota hourly and sends one ping when a fresh weekly window is observed. "
                    "Uses quota, not paid AI credits. An uncertain sent attempt is not retried. "
                    "The agy account may differ from the dashboard's account.";
                const auto answer = QMessageBox::question(owner, morning ? "Enable daily five-hour warm-up?" : "Enable automatic post-reset ping?", message,
                    QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel);
                if (!controller || !checkbox) return;
                if (answer != QMessageBox::Yes) {
                    checkbox->setChecked(false);
                    return;
                }
            }
            const bool ok = family.isEmpty() ? controller->setCodexAutoPing(file, enabled) :
                morning ? controller->setAntigravityMorningPing(family, enabled, time) :
                    controller->setAntigravityAutoPing(family, enabled);
            if (!ok && checkbox) checkbox->setChecked(!enabled);
        });
        header->addWidget(m_title, 1);
        header->addWidget(m_selected);
        header->addWidget(m_value);
        header->addWidget(m_check);
        header->addWidget(m_ping);
        header->addWidget(m_autoPing);
        layout->addLayout(header);
        m_metrics = new QVBoxLayout;
        m_metrics->setSpacing(3);
        layout->addLayout(m_metrics);
        m_note = textLabel({}, 11, false, this);
        m_note->setObjectName("quota-note");
        m_note->setWordWrap(true);
        m_note->setAlignment(Qt::AlignLeft | Qt::AlignTop);
        m_note->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Preferred);
        m_note->setStyleSheet("color:#46586d; background:transparent; border:none;");
        layout->addWidget(m_note);
        m_followup = new QCheckBox("After-reset ping (~11:31)", this);
        m_followup->setObjectName("followup-ping");
        auto followupFont = m_followup->font(); followupFont.setPixelSize(11); m_followup->setFont(followupFont);
        m_followup->setCursor(Qt::PointingHandCursor);
        layout->addWidget(m_followup);
        connect(m_followup, &QCheckBox::clicked, this, [this](bool enabled) {
            const auto family = m_agyFamily;
            if (!m_agyMorning || family.isEmpty()) return;
            QPointer<DesktopController> controller(&m_controller);
            QPointer<QCheckBox> checkbox(m_followup);
            QPointer<QWidget> owner(window());
            if (enabled) {
                const auto answer = QMessageBox::question(owner, "Enable one morning-reset follow-up?",
                    "Send one additional agy ping after the morning warm-up's confirmed five-hour reset?\n\n"
                    "Normally about 11:31 after a 06:30 start. Uses the actual reset plus one minute. "
                    "Skips a missing morning ping, active or exhausted quota, and checks more than ten minutes late. "
                    "Uses quota, with paid AI credits disabled. Does not repeat every five hours.",
                    QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel);
                if (!controller || !checkbox) return;
                if (answer != QMessageBox::Yes) { checkbox->setChecked(false); return; }
            }
            if (!controller->setAntigravityFollowupPing(family, enabled) && checkbox) checkbox->setChecked(!enabled);
        });
    }

    void updateRow(const QVariantMap &entry, const QString &title, const QVariantList &windows,
                   const QVariantMap &numeric = {}) {
        m_agyFamily = m_provider == "antigravity" && windows.size() == 1 ?
            AntigravityWarmup::familyForWindow(windows.first().toMap().value("key").toString()) : QString();
        m_agyMorning = !m_agyFamily.isEmpty() && AntigravityWarmup::isMorningWindow(windows.first().toMap().value("key").toString());
        const bool checking = m_authFile.isEmpty() ? m_controller.checkingProvider(m_provider) :
            m_controller.checkingCodexAuthFile(m_authFile);
        int remaining = -1;
        for (const auto &value : windows) {
            bool valid = false;
            const int next = value.toMap().value("remaining").toInt(&valid);
            if (valid) remaining = remaining < 0 ? qBound(0, next, 100) : qMin(remaining, qBound(0, next, 100));
        }
        const auto colors = quotaColors(remaining);
        const bool selected = entry.value("selected").toBool();
        const bool used = m_controller.settings().value("quotaDisplay") == "used";
        const auto planStyle = m_provider == "codex" ?
            m_controller.codexPlanStyle(entry.value("plan").toString()) : QVariantMap{};
        const auto planLabel = planStyle.value("label").toString();
        const auto planColor = planStyle.value("color").toString();
        m_title->setText(title);
        m_title->setWordWrap(m_agyFamily == "gemini-argon");
        m_title->setToolTip(planLabel.isEmpty() ? title : title + " · " + planLabel);
        m_title->setAccessibleDescription(planLabel);
        const auto titleStyle = QString("color:%1; background:transparent; border:none;")
            .arg(planColor.isEmpty() ? QString("#203148") : planColor);
        if (m_title->styleSheet() != titleStyle) m_title->setStyleSheet(titleStyle);
        m_selected->setVisible(selected);
        m_value->setText(!numeric.isEmpty() ? numeric.value("displayValue").toString() :
            remaining < 0 ? "—" : QString("%1%").arg(used ? 100 - remaining : remaining));
        m_value->setToolTip(!numeric.isEmpty() ? numeric.value("period").toString() : used ? "Quota used" : "Quota remaining");
        if (m_provider == "antigravity" && windows.size() == 1) {
            const auto metric = windows.first().toMap();
            if (metric.contains("displayPercentText")) m_value->setText(metric.value("displayPercentText").toString());
            if (metric.contains("usedPercent")) m_value->setToolTip(
                QString("Reported %1: %2%\nQuota readings are separate from confirmed ping history.")
                .arg(used ? "used" : "remaining")
                .arg(used ? metric.value("usedPercent").toDouble() : 100 - metric.value("usedPercent").toDouble(), 0, 'f', 4));
        }
        m_check->setVisible(!m_authFile.isEmpty());
        m_check->setEnabled(!checking && !m_controller.warmupBusy());
        auto warmup = !m_agyFamily.isEmpty() ? m_controller.antigravityWarmupState(m_agyFamily) :
            m_authFile.isEmpty() ? QVariantMap{} : m_controller.codexWarmupState(m_authFile);
        if (m_agyMorning) {
            warmup["enabled"] = warmup.value("morningEnabled");
            warmup["resetAt"] = warmup.value("morningNextAt");
            warmup["pending"] = false;
            if (!warmup.value("paused").toBool()) warmup["status"] = warmup.value("morningStatus");
        }
        const bool canPing = m_agyFamily.isEmpty() || warmup.value("available").toBool();
        m_ping->setVisible(!m_authFile.isEmpty() || !m_agyFamily.isEmpty());
        m_ping->setEnabled(!m_controller.busy() && canPing);
        m_ping->setAccessibleName("Send ping to " + title);
        m_ping->setToolTip(m_agyFamily.isEmpty() ? "Send a ping to " + title + " (uses quota, no saved rollout)" :
            "Ping the agy CLI account using " + warmup.value("model").toString() + "; paid AI credits disabled");
        const bool autoEnabled = warmup.value("enabled").toBool() && !warmup.value("paused").toBool();
        m_autoPing->setVisible(!m_authFile.isEmpty() || !m_agyFamily.isEmpty());
        m_autoPing->setEnabled(!m_controller.busy() && (canPing || warmup.value("enabled").toBool()));
        m_autoPing->setChecked(autoEnabled);
        m_autoPing->setText(m_agyMorning ? warmup.value("morningTime").toString() : QStringLiteral("Auto"));
        m_autoPing->setAccessibleName((m_agyMorning ? "Daily " + warmup.value("morningTime").toString() + " ping for " : "Automatic post-reset ping for ") + title);
        const auto scheduledAt = QDateTime::fromString(warmup.value("resetAt").toString(), Qt::ISODate);
        m_autoPing->setToolTip(autoEnabled && scheduledAt.isValid()
            ? "Auto-ping scheduled for " + scheduledAt.toLocalTime().toString("ddd HH:mm")
            : autoEnabled ? "Auto-ping enabled; waiting for a known weekly reset"
                          : "Automatically ping shortly after the known weekly reset");
        if (!m_agyFamily.isEmpty()) m_autoPing->setToolTip("agy CLI account · " +
            warmup.value(m_agyMorning ? "morningSummary" : "weeklySummary").toString() +
            "\nQuota is checked before sending; weekly monitoring is hourly.");
        if (m_agyMorning) m_autoPing->setToolTip("agy CLI account · Daily " + warmup.value("morningTime").toString() +
            " local time; targets a reset five hours later. Change the time in Settings. Skips an active session.");
        m_followup->setVisible(m_agyMorning);
        const auto dailyTime = QTime::fromString(warmup.value("morningTime").toString(), "HH:mm");
        m_followup->setText("After-reset ping (~" + dailyTime.addSecs(5 * 3600 + 60).toString("HH:mm") + ")");
        m_followup->setChecked(warmup.value("followupEnabled").toBool());
        m_followup->setEnabled(!m_controller.busy() && (warmup.value("followupEnabled").toBool() ||
            (m_agyMorning && autoEnabled && canPing)));
        m_followup->setAccessibleName("One morning-reset follow-up ping for " + title);
        m_followup->setToolTip("Requires the daily warm-up. Sends once after its confirmed reset + 1 minute; "
            "no repeating five-hour cycle. Disabling the daily warm-up also disables this follow-up.");
        m_check->setAccessibleName("Check " + title);
        m_check->setToolTip("Check " + title + " only");
        const auto sheet = QString(
            "QFrame[quotaTile=\"true\"] { background:%1; border:1px solid %2; border-radius:8px; }"
            "QLabel { color:#203148; background:transparent; border:none; }"
            "QToolButton { background:transparent; border:none; border-radius:4px; }"
            "QToolButton:hover { background:#ffffff; }"
            "QToolButton:focus { border:1px solid #315fb2; }")
            .arg(colors.surface, selected ? "#638ed4" : colors.surface);
        if (sheet != styleSheet()) setStyleSheet(sheet);
        const auto valueStyle = QString("color:%1; background:transparent; border:none;").arg(colors.ink);
        if (m_value->styleSheet() != valueStyle) m_value->setStyleSheet(valueStyle);
        setProperty("quotaRemaining", remaining);
        setProperty("checking", checking);

        // Metrics are persistent too. A quota change does not replace widgets or
        // steal focus from a Check button being used in another row.
        const bool budget = numeric.value("limit").toDouble() > 0;
        const int count = !numeric.isEmpty() ? (budget ? 1 : 0) : int(windows.size());
        while (m_bars.size() < count) {
            auto *label = textLabel({}, 11, false, this);
            auto *bar = new QProgressBar(this);
            bar->setRange(0, 100);
            bar->setTextVisible(false);
            bar->setFixedHeight(5);
            m_metrics->addWidget(label);
            m_metrics->addWidget(bar);
            m_metricLabels.append(label);
            m_bars.append(bar);
        }
        for (int i = 0; i < m_bars.size(); ++i) {
            const bool show = i < count;
            const auto metric = i < windows.size() ? windows[i].toMap() : QVariantMap{};
            m_bars[i]->setVisible(show);
            m_metricLabels[i]->setVisible(show && windows.size() > 1);
            const int left = qBound(0, metric.value("remaining").toInt(), 100);
            m_bars[i]->setValue(budget ? qBound(0, qRound(100 * numeric.value("value").toDouble() /
                numeric.value("limit").toDouble()), 100) : remaining < 0 ? 0 : used ? 100 - left : left);
            m_bars[i]->setAccessibleName(title + " quota");
            const auto barStyle = QString(
                "QProgressBar { background:#ffffff; border:0px; border-radius:2px; }"
                "QProgressBar::chunk { background:%1; border-radius:2px; }")
                .arg(quotaColors(remaining < 0 ? -1 : left).ink);
            if (m_bars[i]->styleSheet() != barStyle) m_bars[i]->setStyleSheet(barStyle);
            const auto reset = resetText(metric.value("resetsAt"), metric.value("resetDescription").toString());
            m_bars[i]->setToolTip(reset);
            m_metricLabels[i]->setText(QString("%1 · %2% %3 · %4")
                .arg(metric.value("label").toString()).arg(used ? 100 - left : left)
                .arg(used ? "used" : "left", reset));
            m_metricLabels[i]->setToolTip(m_metricLabels[i]->text());
        }
        const auto reset = !numeric.isEmpty() ? numeric.value("period").toString() :
            windows.isEmpty() ? (entry.value("lastSuccessAt").toLongLong() > 0 ? QString("No visible quota windows") : QString("Not checked")) :
            resetText(windows.first().toMap().value("resetsAt"), windows.first().toMap().value("resetDescription").toString());
        const bool failed = entry.value("failed").toBool();
        auto note = warmup.value("busy").toBool() ? warmup.value("status").toString() :
            checking ? QString("Checking…%1").arg(windows.isEmpty() ? "" : " · " + reset) :
            failed || !entry.value("lastError").toString().isEmpty() ?
                (entry.value("lastSuccessAt").toLongLong() > 0 ? QString("Check failed · last-known reading") : QString("Check failed · retry")) : reset;
        if (!entry.value("freshness").toString().isEmpty()) note += (note.isEmpty() ? "" : "\n") + entry.value("freshness").toString();
        if (m_controller.settings().value("showPace").toBool()) {
            QStringList projections;
            for (const auto &window : windows) {
                const auto metric = window.toMap();
                const auto text = metric.value("paceInfo").toMap().value("text").toString();
                if (!text.isEmpty()) projections.append((windows.size() > 1 ? metric.value("label").toString() + ": " : "") + text);
            }
            if (!projections.isEmpty()) note += "\n" + projections.join("\n");
        }
        if (!m_authFile.isEmpty()) {
            QStringList scalars;
            for (const auto &value : entry.value("metrics").toList()) {
                const auto metric = value.toMap();
                if (metric.value("visible", true).toBool()) scalars.append(metric.value("label").toString() + ": " + metric.value("displayValue").toString());
            }
            if (!scalars.isEmpty()) note += "\n" + scalars.join(" · ");
        }
        if (!m_agyFamily.isEmpty()) {
            QStringList lines{warmup.value(m_agyMorning ? "morningSummary" : "weeklySummary").toString()};
            if (m_agyMorning) lines.append(warmup.value("followupSummary").toString());
            lines.append(warmup.value("lastPingText").toString());
            lines.append(warmup.value(m_agyMorning ? "morningDetail" : "weeklyDetail").toString());
            if (m_agyMorning && warmup.value("followupEnabled").toBool())
                lines.append(warmup.value("followupDetail").toString());
            lines.removeAll(QString());
            if (!lines.isEmpty()) note += "\n" + lines.join("\n");
        } else if (autoEnabled) {
            const auto schedule = warmup.value("pending").toBool() ? QStringLiteral("Auto-ping queued · fresh weekly quota") :
                scheduledAt.isValid() ? "Auto-ping · " + scheduledAt.toLocalTime().toString("ddd HH:mm") + " · hourly reset monitor" :
                QStringLiteral("Auto-ping · waiting for weekly reset time · hourly reset monitor");
            note += QString(note.isEmpty() ? "" : "\n") + schedule;
        } else if (warmup.value("paused").toBool()) {
            note += (note.isEmpty() ? "" : "\n") + QStringLiteral("Auto-ping paused");
        }
        m_note->setText(note);
        updateNoteHeight();
        const auto checked = entry.value("lastSuccessAt").toLongLong() > 0 ?
            QDateTime::fromMSecsSinceEpoch(entry.value("lastSuccessAt").toLongLong()) : QDateTime{};
        m_note->setToolTip(note + (checked.isValid() ? "\nLast checked " + checked.toLocalTime().toString("HH:mm:ss") : "") +
            (warmup.value("status").toString().isEmpty() ? "" : "\n" + warmup.value("status").toString()));
        setAccessibleName(title + ", " + m_value->text() + (!numeric.isEmpty() ? ", " : used ? " used, " : " remaining, ") + note);
    }

protected:
    void resizeEvent(QResizeEvent *event) override {
        QFrame::resizeEvent(event);
        updateNoteHeight();
    }

private:
    void updateNoteHeight() {
        if (!m_note || !layout()) return;
        const auto margins = layout()->contentsMargins();
        const int textWidth = qMax(1, width() - margins.left() - margins.right());
        // QLabel::heightForWidth includes its existing minimum height. Measuring
        // the text directly lets a card shrink again after a narrower layout.
        const int height = qMax(m_note->fontMetrics().height(), m_note->fontMetrics().boundingRect(
            QRect(0, 0, textWidth, 100000), Qt::TextWordWrap | Qt::AlignLeft, m_note->text()).height());
        if (m_note->minimumHeight() != height) m_note->setMinimumHeight(height);
    }
    DesktopController &m_controller;
    QString m_provider, m_authFile, m_agyFamily;
    bool m_agyMorning = false;
    QLabel *m_title, *m_selected, *m_value, *m_note = nullptr;
    QToolButton *m_check, *m_ping;
    QCheckBox *m_autoPing, *m_followup;
    QVBoxLayout *m_metrics;
    QList<QLabel *> m_metricLabels;
    QList<QProgressBar *> m_bars;
};

class QuotaPanel final : public QFrame {
public:
    QuotaPanel(DesktopController &controller, const QString &provider, const QString &name, QWidget *parent)
        : QFrame(parent) {
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
        auto *outer = new QVBoxLayout(this);
        outer->setContentsMargins(0, 0, 0, 0);
        outer->setSpacing(7);
        auto *header = new QHBoxLayout;
        auto *title = textLabel(name, 14, true, this);
        title->setStyleSheet("color:#293e59; border:none;");
        count = textLabel({}, 11, false, this);
        count->setSizePolicy(QSizePolicy::Minimum, QSizePolicy::Preferred);
        count->setStyleSheet("color:#576a80; border:none;");
        check = new QPushButton(provider == "codex" ? "Check all" : "Refresh", this);
        check->setObjectName("check-provider:" + provider);
        check->setToolTip(provider == "codex" ? "Check every Codex account in parallel" : "Refresh only " + name);
        check->setCursor(Qt::PointingHandCursor);
        header->addWidget(title, 1);
        header->addWidget(count);
        header->addWidget(check);
        outer->addLayout(header);
        rows = new QVBoxLayout;
        rows->setContentsMargins(0, 0, 0, 0);
        rows->setSpacing(6);
        outer->addLayout(rows);
        outer->addStretch(1);
        connect(check, &QPushButton::clicked, this, [&controller, provider] {
            if (provider == "codex") controller.checkAllCodexAuthFiles();
            else controller.checkProvider(provider);
        });
    }
    QLabel *count;
    QPushButton *check;
    QVBoxLayout *rows;
};

TrayPopup::TrayPopup(DesktopController &controller)
    : QFrame(nullptr, Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint), m_controller(controller) {
    setObjectName("quotaPopup");
    setWindowTitle("CodexBar Quotas");
    setAttribute(Qt::WA_DeleteOnClose, false);
    // Qt::Popup implicitly grabs keyboard AND pointer on X11, blocking desktop
    // screenshot shortcuts and screenshot overlays. This is a non-modal tool:
    // keep it visible on focus loss and observe outside clicks without a grab.
    setWindowModality(Qt::NonModal);
    connect(&m_pointer, &X11PointerObserver::pointerPressed, this, [this](const QPoint &position) {
        if (!isVisible() || frameGeometry().contains(position)) return;
        m_outsidePosition = position;
        m_outsideDismissed.start();
        hide();
    }, Qt::QueuedConnection);
    setStyleSheet(
        "QFrame#quotaPopup { background:#f6f8fb; border:1px solid #cbd5e2; border-radius:12px; }"
        "QPushButton { color:#263c57; background:#ffffff; border:1px solid #cbd5e2; border-radius:5px; padding:5px 9px; }"
        "QPushButton:hover { background:#e8eff8; border-color:#8ea8ce; }"
        "QPushButton:focus { border:1px solid #315fb2; }"
        "QPushButton:disabled { color:#6c7a8b; background:#edf1f6; }"
        "QScrollArea { background:transparent; border:none; }"
        "QToolButton { color:#263c57; border:none; padding:4px; }"
        "QToolButton:hover { background:#e3eaf3; border-radius:4px; }");
    auto *outer = new QVBoxLayout(this);
    outer->setContentsMargins(14, 12, 14, 12);
    outer->setSpacing(10);
    auto *heading = new QHBoxLayout;
    auto *icon = new QLabel(this);
    icon->setPixmap(QIcon(":/icon.svg").pixmap(27, 27));
    auto *title = textLabel("CodexBar", 19, true, this);
    title->setStyleSheet("color:#1c304b;");
    auto *settings = new QPushButton("Settings", this);
    settings->setObjectName("settings");
    auto *close = new QToolButton(this);
    close->setIcon(style()->standardIcon(QStyle::SP_TitleBarCloseButton));
    close->setToolTip("Close popup (Esc)");
    close->setAccessibleName("Close popup");
    heading->addWidget(icon);
    heading->addWidget(title, 1);
    heading->addWidget(settings);
    heading->addWidget(close);
    outer->addLayout(heading);
    m_status = textLabel({}, 11, false, this);
    m_status->setStyleSheet("color:#576a80;");
    outer->addWidget(m_status);
    m_scroll = new QScrollArea(this);
    m_scroll->setObjectName("quotaScroll");
    m_scroll->setWidgetResizable(true);
    m_scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_content = new QWidget;
    m_content->setAutoFillBackground(false);
    m_columns = new QHBoxLayout(m_content);
    m_columns->setContentsMargins(0, 0, 0, 0);
    m_columns->setSpacing(14);
    m_scroll->setWidget(m_content);
    m_content->setAutoFillBackground(false);
    outer->addWidget(m_scroll, 1);
    auto *footer = new QHBoxLayout;
    auto *dashboard = new QPushButton("Open dashboard", this);
    dashboard->setToolTip("Open the full Usage and Spending window");
    m_refresh = new QPushButton("Refresh providers", this);
    m_refresh->setToolTip("Refresh the selected Codex account and configured providers; other Codex accounts stay cached");
    auto *quit = new QPushButton("Quit", this);
    footer->addWidget(dashboard);
    footer->addWidget(m_refresh);
    footer->addStretch(1);
    footer->addWidget(quit);
    outer->addLayout(footer);
    connect(close, &QToolButton::clicked, this, &QWidget::hide);
    connect(dashboard, &QPushButton::clicked, this, [this] { hide(); m_controller.showWindow("usage"); });
    connect(settings, &QPushButton::clicked, this, [this] { hide(); m_controller.showWindow("settings"); });
    connect(m_refresh, &QPushButton::clicked, &controller, &DesktopController::refresh);
    connect(quit, &QPushButton::clicked, qApp, &QCoreApplication::quit);
    connect(new QShortcut(QKeySequence(Qt::Key_Escape), this), &QShortcut::activated, this, &QWidget::hide);
    m_sync.setSingleShot(true);
    connect(&m_sync, &QTimer::timeout, this, &TrayPopup::syncNow);
    connect(&controller, &DesktopController::changed, this, &TrayPopup::scheduleSync);
    connect(&controller, &DesktopController::settingsChanged, this, &TrayPopup::scheduleSync);
    connect(&controller, &DesktopController::codexAuthFilesChanged, this, &TrayPopup::scheduleSync);
    syncNow();
}

TrayPopup::~TrayPopup() = default;

void TrayPopup::showEvent(QShowEvent *event) {
    QFrame::showEvent(event);
    m_pointer.start();
}

void TrayPopup::hideEvent(QHideEvent *event) {
    m_pointer.stop();
    QFrame::hideEvent(event);
}

void TrayPopup::scheduleSync() { if (!m_sync.isActive()) m_sync.start(0); }

void TrayPopup::syncNow() {
    m_sync.stop();
    const auto settings = m_controller.settings();
    const auto entries = m_controller.usageEntries();
    QStringList providers = settings.value("provider") == "custom" ? settings.value("providerOrder").toStringList() : QStringList{};
    if (providers.isEmpty()) {
        for (const auto &entry : entries) {
            const auto provider = entry.toMap().value("provider").toString();
            if (!providers.contains(provider)) providers.append(provider);
        }
    }
    if (providers.isEmpty() && !QStringList{"all", "both", "enabled"}.contains(settings.value("provider").toString()))
        providers.append(settings.value("provider").toString());

    QSet<QString> liveTiles;
    for (int group = 0; group < providers.size(); ++group) {
        const auto &provider = providers[group];
        auto *panel = m_panels.value(provider);
        if (!panel) {
            panel = new QuotaPanel(m_controller, provider, displayProvider(provider, m_controller.providers()), m_content);
            panel->setObjectName("quota-panel:" + provider);
            m_panels.insert(provider, panel);
        }
        if (m_columns->indexOf(panel) != group) m_columns->insertWidget(group, panel, 1);
        panel->check->setEnabled(!m_controller.checkingProvider(provider) && !m_controller.warmupBusy());
        const auto providerAccounts = std::count_if(entries.cbegin(), entries.cend(), [&](const QVariant &v) {
            return v.toMap().value("provider") == provider;
        });
        int index = 0;
        for (const auto &value : entries) {
            const auto entry = value.toMap();
            if (entry.value("provider").toString() != provider) continue;
            const auto auth = entry.value("authFile").toString();
            QVariantList windows, numbers;
            for (const auto &metric : entry.value("windows").toList())
                if (metric.toMap().value("visible", true).toBool()) windows.append(metric);
            for (const auto &metric : entry.value("metrics").toList())
                if (metric.toMap().value("visible", true).toBool()) numbers.append(metric);
            auto metrics = windows;
            metrics.append(numbers);
            const auto metricOrder = settings.value("metricOrder").toStringList();
            std::stable_sort(metrics.begin(), metrics.end(), [&](const QVariant &a, const QVariant &b) {
                const auto rank = [&](const QVariant &v) {
                    const int n = metricOrder.indexOf(provider + "/" + v.toMap().value("key").toString());
                    return n < 0 ? 10000 : n;
                };
                return rank(a) < rank(b);
            });
            const bool codex = provider == "codex";
            const int rows = codex || metrics.isEmpty() ? 1 : int(metrics.size());
            for (int i = 0; i < rows; ++i) {
                const auto metric = i < metrics.size() ? metrics[i].toMap() : QVariantMap{};
                const bool scalar = metric.contains("kind");
                const auto accountKey = entry.value("accountKey", QString::number(entry.value("accountNumber", 0).toInt())).toString();
                const QString key = codex ? provider + ":" + auth : provider + ":" +
                    accountKey + ":" + metric.value("key", "pending").toString();
                QString title = codex ? entry.value("accountLabel", "Codex").toString() :
                    metric.value("label", "Quota").toString();
                if (!codex && providerAccounts > 1) title += " · Account " + QString::number(entry.value("accountNumber").toInt());
                auto *tile = m_tiles.value(key);
                if (!tile) {
                    tile = new QuotaTile(m_controller, provider, auth, panel);
                    tile->setObjectName("quota-row:" + key);
                    m_tiles.insert(key, tile);
                }
                if (panel->rows->indexOf(tile) != index) panel->rows->insertWidget(index, tile);
                tile->updateRow(entry, title, codex ? windows : scalar || metric.isEmpty() ? QVariantList{} : QVariantList{metric},
                    !codex && scalar ? metric : QVariantMap{});
                liveTiles.insert(key);
                ++index;
            }
        }
        if (index == 0) {
            const auto key = provider + ":pending";
            auto *tile = m_tiles.value(key);
            if (!tile) {
                tile = new QuotaTile(m_controller, provider, {}, panel);
                tile->setObjectName("quota-row:" + key);
                panel->rows->addWidget(tile);
                m_tiles.insert(key, tile);
            }
            tile->updateRow({}, "Waiting for quota", {});
            liveTiles.insert(key);
        }
        panel->count->setText(QString("%1 %2").arg(index).arg(provider == "codex" ?
            (index == 1 ? "account" : "accounts") : (index == 1 ? "metric" : "metrics")));
    }
    // Structure only changes for added/removed accounts or provider windows.
    // Ordinary responses and 30-second clock ticks retain every widget identity.
    for (const auto &key : m_tiles.keys())
        if (!liveTiles.contains(key)) delete m_tiles.take(key);
    for (const auto &provider : m_panels.keys())
        if (!providers.contains(provider)) delete m_panels.take(provider);
    const auto status = m_controller.busy() ? "Checking quotas…" : !m_controller.error().isEmpty() ? m_controller.error() :
        m_controller.updated().isEmpty() ? "Check an account to load its quota" : "Latest check " + m_controller.updated() + " · per-account ages below";
    const auto caption = (settings.value("quotaDisplay") == "used" ? QString("Quota used · ") : QString("Quota remaining · ")) + status;
    m_status->setText(caption);
    m_status->setToolTip(caption + (m_controller.cacheError().isEmpty() ? "" : "\n" + m_controller.cacheError()));
    m_refresh->setEnabled(!m_controller.busy());
}

QRect TrayPopup::placedGeometry(const QRect &available, const QPoint &anchor, const QSize &desired) {
    const int width = qMin(desired.width(), available.width());
    const int height = qMin(desired.height(), available.height());
    const int x = qBound(available.left(), anchor.x() - width / 2, available.right() - width + 1);
    const int below = qMax(available.top(), anchor.y() + 8);
    const int y = qBound(available.top(), below + height <= available.bottom() + 1 ? below : anchor.y() - height - 8,
        available.bottom() - height + 1);
    return {x, y, width, height};
}

void TrayPopup::sizeForScreen(const QRect &available) {
    const bool columns = m_panels.size() == 2 && available.width() >= 700;
    m_columns->setDirection(columns ? QBoxLayout::LeftToRight : QBoxLayout::TopToBottom);
    const int width = qMin(columns ? 740 : 420, available.width());
    setFixedWidth(width);
    m_columns->activate();
    const int contentHeight = m_content->sizeHint().height();
    setFixedHeight(qMin(available.height(), qMax(240, contentHeight + 128)));
}

void TrayPopup::toggleAt(const QPoint &anchor) {
    if (isVisible()) { hide(); return; }
    // An icon click may first arrive as an outside click, then as SNI Activate.
    // Do not reopen the panel for that same click; a later activation can open it.
    if (m_outsideDismissed.isValid() && m_outsideDismissed.elapsed() < 250 &&
        (anchor - m_outsidePosition).manhattanLength() < 8) {
        m_outsideDismissed.invalidate();
        return;
    }
    m_outsideDismissed.invalidate();
    syncNow();
    auto *screen = QGuiApplication::screenAt(anchor);
    if (!screen) screen = QGuiApplication::primaryScreen();
    if (!screen) return;
    const auto available = screen->availableGeometry().adjusted(8, 8, -8, -8);
    sizeForScreen(available);
    setGeometry(placedGeometry(available, anchor, size()));
    show();
    raise();
    activateWindow();
    // No network activity on open. Check and Check all are explicit, and updating
    // their results never shows, hides, recreates, or repositions this window.
}
