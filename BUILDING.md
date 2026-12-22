# 构建 Android 版

从仓库根目录执行。源码包不含预编译的着色器转换器和个人签名。建议用 Linux x86-64 构建转换器。Windows 可用 Docker Desktop 生成同一份转换器，再使用 PowerShell 打包。

## 环境与依赖

- Android SDK Platform 35、Build Tools 35.0.0、NDK 28.2.13676358、JDK 17 或更高版本、CMake、Ninja。
- Linux 需要 Bash、Git、curl、tar、zip、unzip 和 Docker。将 ANDROID_HOME 指向 SDK，并将 JDK 的 bin 加入 PATH。
- 构建目标为 arm64-v8a。使用上游指定的 Vulkan-Headers 和 Ryubing 源码。下面的命令只适用于新的依赖目录。

~~~bash
mkdir -p private/third_party/ryubing
git clone --depth 1 --branch v1.4.357 https://github.com/KhronosGroup/Vulkan-Headers private/third_party/Vulkan-Headers-1.4.357
curl -fL --retry 3 https://codeberg.org/Software_arch/Ryubing/archive/a82350bb77.tar.gz -o private/third_party/ryubing.tar.gz
tar -xzf private/third_party/ryubing.tar.gz -C private/third_party/ryubing --strip-components=1
docker run --rm -v "$PWD:/src" -w /src mcr.microsoft.com/dotnet/sdk:10.0 sh games/p5r/tools/build_harness_android.sh
~~~

确认生成了 private/build/spirv_harness_android/libspirvharness.so。可选的纯文字图标由安装了 Pillow 的 Python 执行 `python3 games/p5r/tools/make_text_icon.py private/p5r/icon` 生成。

## 签名和打包

如果没有 Android 调试签名，可在本机生成。勿将私有签名或密码上传到仓库。

~~~bash
mkdir -p "$HOME/.android"
if [ ! -f "$HOME/.android/debug.keystore" ]; then
  keytool -genkeypair -keystore "$HOME/.android/debug.keystore" -storepass android -keypass android -alias androiddebugkey -keyalg RSA -keysize 2048 -validity 10000 -dname "CN=Android Debug,O=Android,C=US"
fi
bash games/p5r/tools/build_android.sh
~~~

产物位于 private/p5r/apk_nce/p5r.apk。Windows 需要配置 JAVA_HOME、ANDROID_HOME、VULKAN_SDK 和同一路径的转换器、调试签名。用 `powershell -ExecutionPolicy Bypass -File android/build_apk.ps1 -Game p5r -Nce -TestPackage` 构建隔离版。该命令不会自动安装。

## 快速检查

~~~bash
python3 tests/deck_overlay_shader_test.py
mkdir -p private/check
javac -encoding UTF-8 -d private/check games/p5r/java/io/github/p5rrecomp/{ControllerStyleRules,PadStyle,TouchDeck}.java tests/{ControllerStyleRulesTest,TouchDeckTest}.java
java -ea -cp private/check io.github.p5rrecomp.ControllerStyleRulesTest
java -ea -cp private/check io.github.p5rrecomp.TouchDeckTest
~~~
