#!/usr/bin/env bash
set -euo pipefail

# Generates a complete Mutual TLS (mTLS) PKI for ESP32 MQTT LED Control (v3):
#   1. Self-signed Root CA (certs/ca.crt, certs/ca.key)
#   2. Mosquitto server certificate with SAN (certs/server.crt, certs/server.key)
#   3. ESP32 client certificate with CN=esp32-led-subscriber (certs/esp32.crt, certs/esp32.key)
#   4. MQTTX/CLI client certificate with CN=mqttx-controller (certs/mqttx.crt, certs/mqttx.key)
#
# Automatically exports:
#   - ../MQTT/ca_cert.h      (Root CA certificate for verifying the Mosquitto server)
#   - ../MQTT/client_cert.h  (ESP32 client cert + private key for mTLS; gitignored!)
#
# Usage:
#   cd mosquitto
#   ./generate_certs.sh <BROKER_LAN_IP>
# Example:
#   ./generate_certs.sh 192.168.1.10

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
CERT_DIR="$SCRIPT_DIR/certs"
IDF_CERT_DIR="$SCRIPT_DIR/../main/certs"

ESP32_CN="esp32-led-subscriber"
MQTTX_CN="mqttx-controller"

BROKER_IP="${1:-}"
if [[ -z "$BROKER_IP" ]]; then
  echo "Usage: $0 <BROKER_LAN_IP>"
  echo "Find the host IP with 'ip -4 addr show'"
  exit 1
fi

mkdir -p "$CERT_DIR"

echo "==> 1. Generating Root CA key and self-signed certificate..."
openssl genrsa -out "$CERT_DIR/ca.key" 2048
openssl req -x509 -new -nodes \
  -key "$CERT_DIR/ca.key" \
  -sha256 -days 3650 \
  -subj "/CN=ESP32-LED-MQTT-CA" \
  -addext "basicConstraints=critical,CA:TRUE" \
  -addext "keyUsage=critical,keyCertSign,cRLSign" \
  -addext "subjectKeyIdentifier=hash" \
  -out "$CERT_DIR/ca.crt"

echo "==> 2. Generating Mosquitto server key and certificate for $BROKER_IP..."
openssl genrsa -out "$CERT_DIR/server.key" 2048
openssl req -new \
  -key "$CERT_DIR/server.key" \
  -subj "/CN=$BROKER_IP" \
  -out "$CERT_DIR/server.csr"

cat > "$CERT_DIR/server_ext.cnf" <<EOF
basicConstraints=CA:FALSE
keyUsage=critical,digitalSignature,keyEncipherment
extendedKeyUsage=serverAuth
subjectKeyIdentifier=hash
authorityKeyIdentifier=keyid,issuer
subjectAltName=IP:${BROKER_IP},IP:127.0.0.1,DNS:localhost
EOF

openssl x509 -req \
  -in "$CERT_DIR/server.csr" \
  -CA "$CERT_DIR/ca.crt" \
  -CAkey "$CERT_DIR/ca.key" \
  -CAcreateserial \
  -out "$CERT_DIR/server.crt" \
  -days 3650 -sha256 \
  -extfile "$CERT_DIR/server_ext.cnf"

echo "==> 3. Generating ESP32 mTLS client key and certificate (CN=$ESP32_CN)..."
openssl genrsa -out "$CERT_DIR/esp32.key" 2048
openssl req -new \
  -key "$CERT_DIR/esp32.key" \
  -subj "/CN=$ESP32_CN" \
  -out "$CERT_DIR/esp32.csr"

cat > "$CERT_DIR/client_ext.cnf" <<EOF
basicConstraints=CA:FALSE
keyUsage=critical,digitalSignature,keyEncipherment
extendedKeyUsage=clientAuth
subjectKeyIdentifier=hash
authorityKeyIdentifier=keyid,issuer
EOF

openssl x509 -req \
  -in "$CERT_DIR/esp32.csr" \
  -CA "$CERT_DIR/ca.crt" \
  -CAkey "$CERT_DIR/ca.key" \
  -CAcreateserial \
  -out "$CERT_DIR/esp32.crt" \
  -days 3650 -sha256 \
  -extfile "$CERT_DIR/client_ext.cnf"

echo "==> 4. Generating MQTTX/CLI mTLS client key and certificate (CN=$MQTTX_CN)..."
openssl genrsa -out "$CERT_DIR/mqttx.key" 2048
openssl req -new \
  -key "$CERT_DIR/mqttx.key" \
  -subj "/CN=$MQTTX_CN" \
  -out "$CERT_DIR/mqttx.csr"

openssl x509 -req \
  -in "$CERT_DIR/mqttx.csr" \
  -CA "$CERT_DIR/ca.crt" \
  -CAkey "$CERT_DIR/ca.key" \
  -CAcreateserial \
  -out "$CERT_DIR/mqttx.crt" \
  -days 3650 -sha256 \
  -extfile "$CERT_DIR/client_ext.cnf"

# Remove temporary CSRs, extension configs, and CA serial file
rm -f \
  "$CERT_DIR/server.csr" "$CERT_DIR/server_ext.cnf" \
  "$CERT_DIR/esp32.csr" "$CERT_DIR/mqttx.csr" "$CERT_DIR/client_ext.cnf" \
  "$CERT_DIR/ca.srl"

# Restrict private key (and ACL file) permissions to owner read/write only
chmod 600 \
  "$CERT_DIR/ca.key" \
  "$CERT_DIR/server.key" \
  "$CERT_DIR/esp32.key" \
  "$CERT_DIR/mqttx.key"
if [[ -f "$SCRIPT_DIR/aclfile" ]]; then
  chmod 600 "$SCRIPT_DIR/aclfile"
fi

echo "==> 5. Exporting Root CA certificate to $CA_HEADER..."
mkdir -p "$IDF_CERT_DIR"
echo "==> 5. Exporting Root CA PEM to $IDF_CERT_DIR/ca_cert.pem..."
cp "$CERT_DIR/ca.crt" "$IDF_CERT_DIR/ca_cert.pem"

echo "==> 6. Exporting ESP32 mTLS client cert & private key to $IDF_CERT_DIR/..."
cp "$CERT_DIR/esp32.crt" "$IDF_CERT_DIR/client_cert.pem"
cp "$CERT_DIR/esp32.key" "$IDF_CERT_DIR/client_key.pem"
chmod 600 "$IDF_CERT_DIR/client_key.pem"

echo "==> 7. Verifying mTLS certificate chains and X.509 purposes..."
openssl verify -CAfile "$CERT_DIR/ca.crt" -purpose sslserver "$CERT_DIR/server.crt"
openssl verify -CAfile "$CERT_DIR/ca.crt" -purpose sslclient "$CERT_DIR/esp32.crt"
openssl verify -CAfile "$CERT_DIR/ca.crt" -purpose sslclient "$CERT_DIR/mqttx.crt"

echo ""
echo "Done! Generated mTLS PKI:"
echo "  - $CERT_DIR/ca.crt        (CA file for Mosquitto & MQTTX)"
echo "  - $CERT_DIR/server.crt    (Mosquitto server certificate)"
echo "  - $CERT_DIR/server.key    (Mosquitto server private key — gitignored)"
echo "  - $CERT_DIR/esp32.crt     (ESP32 client certificate, CN=$ESP32_CN — gitignored)"
echo "  - $CERT_DIR/esp32.key     (ESP32 client private key — gitignored)"
echo "  - $CERT_DIR/mqttx.crt     (MQTTX client certificate, CN=$MQTTX_CN — gitignored)"
echo "  - $CERT_DIR/mqttx.key     (MQTTX client private key — gitignored)"
echo "  - $CA_HEADER              (Embedded Root CA header for ESP32)"
echo "  - $CLIENT_HEADER          (Embedded ESP32 client cert & key — gitignored)"
