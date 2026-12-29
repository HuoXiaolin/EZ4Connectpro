#pragma once

#include <QLineEdit>
#include <QSpinBox>
#include <QUrl>

// Allow a gateway copied from the address bar, but never store a path or a login ticket.
inline bool normalizeGateway(QLineEdit *host, QSpinBox *port)
{
    QString value = host->text().trimmed();
    if (value.isEmpty() || value.contains('@') || (value.endsWith(':') && !value.contains("::"))) return false;
    if (!value.contains("://"))
    {
        if (value.count(':') > 1 && !value.startsWith('[')) value = '[' + value + ']';
        value.prepend("https://");
    }
    const QUrl address(value, QUrl::StrictMode);
    if (!address.isValid() || (address.scheme() != "https" && address.scheme() != "http")
        || address.host().isEmpty() || address.port(port->value()) < 1 || address.hasQuery()
        || address.hasFragment() || (!address.path().isEmpty() && address.path() != "/"))
        return false;
    if (address.port() > 0) port->setValue(address.port());
    if (host->text() != address.host()) host->setText(address.host());
    return true;
}
