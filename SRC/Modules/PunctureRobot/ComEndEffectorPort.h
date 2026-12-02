#pragma once

#include <QHash>
#include <QObject>
#include <QSerialPort>
#include <QStringList>

class ComEndEffectorPort : public QObject {
    Q_OBJECT
public:
    using QObject::QObject;
    virtual QStringList names() const = 0;
    virtual QString description(const QString&) const { return {}; }
    virtual bool open(const QString& name) = 0;
    virtual bool isOpen() const = 0;
    virtual bool write(const QByteArray& bytes) = 0;
    virtual void close() = 0;
    virtual QString error() const = 0;

signals:
    void received(const QByteArray& bytes);
    void failed(const QString& reason);
};

class QtComEndEffectorPort final : public ComEndEffectorPort {
public:
    explicit QtComEndEffectorPort(QObject* parent);
    QStringList names() const override;
    QString description(const QString& name) const override;
    bool open(const QString& name) override;
    bool isOpen() const override { return m_port.isOpen(); }
    bool write(const QByteArray& bytes) override;
    void close() override;
    QString error() const override { return m_port.errorString(); }

private:
    QSerialPort m_port;
    mutable QHash<QString, QString> m_descriptions;
};
