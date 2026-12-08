#!/bin/sh
# Why this exists: the service was live and unreachable. nftables drops everything but SSH, so a request from
# any other machine on the LAN died before TLS; and the certificate's DNS name `basement.local` had nothing
# publishing it, so a phone had no name to dial that would match the SAN.
#
# It keeps the identity: no new certificate, no new address. It opens the one port the service listens on and
# publishes the name the certificate already carries.
set -eu

CONF=/etc/nftables.conf
if ! grep -q "dport 8443" "$CONF"; then
    sed -i 's/^    tcp dport 22 accept$/    tcp dport 22 accept\n    tcp dport 8443 accept\n    udp dport 5353 accept\n    tcp dport 5353 accept/' "$CONF"
fi
nft -f "$CONF"

echo "--- nft input chain"
nft list chain inet filter input | sed -n '1,14p'

echo "--- avahi"
DEBIAN_FRONTEND=noninteractive apt-get install -y avahi-daemon >/var/log/avahi-install.log 2>&1 \
    || echo "apt-get failed; see /var/log/avahi-install.log"
tail -2 /var/log/avahi-install.log 2>/dev/null || true
if [ -x /usr/sbin/avahi-daemon ]; then
    printf '192.168.0.15 basement.local\n' > /etc/avahi/hosts
    systemctl enable --now avahi-daemon >/dev/null 2>&1 || true
    systemctl restart avahi-daemon || true
    sleep 1
    echo "avahi: $(systemctl is-active avahi-daemon)"
    avahi-resolve -n basement.local || true
fi

echo "--- the name the certificate carries, verified against its own bytes"
curl -sS -m 6 --cacert /srv/basement-chat/data/basement-chat-cert.pem \
    --resolve basement.local:8443:192.168.0.15 https://basement.local:8443/health || true
echo
