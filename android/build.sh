#!/bin/sh
set -eu
cd "$(dirname "$0")"
sdk=${ANDROID_HOME:?Set ANDROID_HOME}
bt="$sdk/build-tools/${BUILD_TOOLS:-36.0.0}"
jar="$sdk/platforms/${PLATFORM:-android-35}/android.jar"
out=$(mktemp -d)
mkdir -p "$out/classes" "$out/assets" build
cp ../host/src/cards_p65_043.inc "$out/assets/cards.txt"
"$bt/aapt2" compile --dir res -o "$out/res.zip"
"$bt/aapt2" link -I "$jar" --manifest AndroidManifest.xml -A "$out/assets" -o "$out/base.apk" "$out/res.zip"
javac --release 11 -encoding UTF-8 -cp "$jar" -d "$out/classes" src/*.java
"$bt/d8" --min-api 28 --lib "$jar" --output "$out" "$out"/classes/io/github/hcy917/cardstudio/*.class
(cd "$out" && jar uf base.apk classes.dex)
"$bt/zipalign" -f 4 "$out/base.apk" "$out/aligned.apk"
key=${BANDKIT_KEY:-build/local.jks}
if [ ! -f "$key" ]; then
    keytool -genkeypair -keystore "$key" -alias studio -keyalg RSA -keysize 3072 -validity 9000 -dname 'CN=Card Studio Local' -storepass android -keypass android
fi
apk=build/CardStudio-1.0.apk
"$bt/apksigner" sign --ks "$key" --ks-pass pass:android --out "$apk" "$out/aligned.apk"
"$bt/apksigner" verify --verbose "$apk"
