#pragma once

#include <QJsonObject>
#include <QObject>
#include <QStringList>
#include <QTimer>
#include <QVariantList>

#include "config.h"
#include "daemonclient.h"
#include "moat.h"
#include "paths.h"
#include "status.h"

// The window's connection to the daemon and its own copy of the settings.
// Every user action is a method QML can call; state changes arrive over the
// daemon's Unix socket as events.
class Backend : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString state READ state NOTIFY statusChanged)
    Q_PROPERTY(int progress READ progress NOTIFY statusChanged)
    Q_PROPERTY(QString phase READ phase NOTIFY statusChanged)
    Q_PROPERTY(QString errorCode READ errorCode NOTIFY statusChanged)
    Q_PROPERTY(QString errorDetail READ errorDetail NOTIFY statusChanged)
    Q_PROPERTY(bool useBridges READ useBridges NOTIFY configChanged)
    Q_PROPERTY(bool allowLocalNetwork READ allowLocalNetwork NOTIFY configChanged)
    Q_PROPERTY(bool allowDirectUdp READ allowDirectUdp NOTIFY configChanged)
    Q_PROPERTY(bool allowDirectIpv6 READ allowDirectIpv6 NOTIFY configChanged)
    Q_PROPERTY(QStringList bridges READ bridges NOTIFY configChanged)
    Q_PROPERTY(QString languageSetting READ languageSetting NOTIFY languageChanged)
    Q_PROPERTY(QString language READ language NOTIFY languageChanged)
    Q_PROPERTY(QVariantList logs READ logs NOTIFY logsChanged)
    Q_PROPERTY(bool daemonConnected READ daemonConnected NOTIFY daemonConnectedChanged)
    Q_PROPERTY(bool moatBusy READ moatBusy NOTIFY moatBusyChanged)
    Q_PROPERTY(QString noticeCode READ noticeCode NOTIFY noticeChanged)
    Q_PROPERTY(QString noticeDetail READ noticeDetail NOTIFY noticeChanged)
    Q_PROPERTY(bool noticeIsError READ noticeIsError NOTIFY noticeChanged)
    Q_PROPERTY(QString configPath READ configPath CONSTANT)
    Q_PROPERTY(QStringList moatTransports READ moatTransports CONSTANT)

public:
    explicit Backend(QObject *parent = nullptr);

    QString state() const { return m_status.state; }
    int progress() const { return m_status.progress; }
    QString phase() const { return m_status.phase; }
    QString errorCode() const { return m_status.errorCode; }
    QString errorDetail() const { return m_status.detail; }
    bool useBridges() const { return m_config.useBridges; }
    bool allowLocalNetwork() const { return m_config.allowLocalNetwork; }
    bool allowDirectUdp() const { return m_config.allowDirectUdp; }
    bool allowDirectIpv6() const { return m_config.allowDirectIpv6; }
    QStringList bridges() const { return m_config.bridges; }
    QString languageSetting() const { return m_config.language; }
    QString language() const { return Paths::resolveLanguage(m_config.language); }
    QVariantList logs() const { return m_logs; }
    bool daemonConnected() const { return m_daemonConnected; }
    bool moatBusy() const { return m_moatBusy; }
    QString noticeCode() const { return m_noticeCode; }
    QString noticeDetail() const { return m_noticeDetail; }
    bool noticeIsError() const { return m_noticeIsError; }
    QString configPath() const { return Paths::configFile(); }
    QStringList moatTransports() const;

    Q_INVOKABLE void toggle();
    Q_INVOKABLE void turnOn();
    Q_INVOKABLE void turnOff();
    Q_INVOKABLE void newIdentity();
    Q_INVOKABLE void refresh();
    Q_INVOKABLE void setUseBridges(bool value);
    Q_INVOKABLE void setAllowLocalNetwork(bool value);
    Q_INVOKABLE void setAllowDirectUdp(bool value);
    Q_INVOKABLE void setAllowDirectIpv6(bool value);
    Q_INVOKABLE bool addBridges(const QString &text);
    Q_INVOKABLE void removeBridge(int index);
    Q_INVOKABLE void clearBridges();
    Q_INVOKABLE void applyBridges();
    Q_INVOKABLE void fetchMoat(const QString &transport);
    Q_INVOKABLE void setLanguage(const QString &setting);
    Q_INVOKABLE void clearLogs();
    Q_INVOKABLE void copyLogs();
    Q_INVOKABLE QString logsText() const;
    Q_INVOKABLE void dismissNotice();

signals:
    void statusChanged();
    void configChanged();
    void languageChanged();
    void logsChanged();
    void daemonConnectedChanged();
    void moatBusyChanged();
    void noticeChanged();

private:
    void connectToDaemon();
    void scheduleReconnect();
    void applyStatus(const TorStatus &status);
    void applyMoatResult(const QStringList &bridges, const QString &error);
    void appendLog(const QJsonObject &entry);
    void setNotice(const QString &code, const QString &detail = {}, bool isError = false);
    bool saveConfig();

    Config m_config;
    TorStatus m_status;
    DaemonClient m_client;
    MoatClient m_moat;
    QTimer m_reconnect;
    QVariantList m_logs;
    bool m_daemonConnected = false;
    bool m_moatBusy = false;
    QString m_noticeCode;
    QString m_noticeDetail;
    bool m_noticeIsError = false;
};
