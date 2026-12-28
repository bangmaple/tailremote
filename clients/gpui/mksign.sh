# Run on the Mac once: a self-signed code signing identity in its own keychain, so the app keeps its permissions across rebuilds.
set -e
dir="$HOME/.config/tailremote"; kc="$HOME/Library/Keychains/tailremote-signing.keychain-db"
[ -f "$kc" ] && { echo "keychain exists"; exit 0; }
umask 077; mkdir -p "$dir"; tmp=$(mktemp -d); cd "$tmp"
/usr/bin/openssl rand -hex 24 > "$dir/signing.pw"; pw=$(cat "$dir/signing.pw")
cat > ext.cnf <<'C'
[req]
distinguished_name=dn
x509_extensions=v3
prompt=no
[dn]
CN=TailRemote Local Signing
[v3]
keyUsage=critical,digitalSignature
extendedKeyUsage=critical,codeSigning
basicConstraints=critical,CA:false
C
/usr/bin/openssl req -x509 -newkey rsa:2048 -nodes -days 3650 -config ext.cnf -keyout key.pem -out cert.pem 2>/dev/null
/usr/bin/openssl pkcs12 -export -inkey key.pem -in cert.pem -out id.p12 -passout pass:"$pw"
security create-keychain -p "$pw" "$kc"
security set-keychain-settings "$kc"
security unlock-keychain -p "$pw" "$kc"
security import id.p12 -k "$kc" -P "$pw" -T /usr/bin/codesign >/dev/null
security set-key-partition-list -S apple-tool:,apple: -s -k "$pw" "$kc" >/dev/null
security list-keychains -d user | tr -d '" ' | { cat; echo "$kc"; } | tr '\n' '\0' | xargs -0 security list-keychains -d user -s
cd /; rm -rf "$tmp"
echo "identity created"
