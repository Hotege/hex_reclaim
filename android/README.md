# Android app

An Android Studio project that builds the game as an app: against the computer, or two players on one device. The rules and the computer player are the C library in the root of this repository, compiled with the NDK and called through JNI. The app uses no libraries beyond the Android framework. Its texts are in English and Chinese.

## Requirements

- A version of Android Studio that supports Android Gradle plugin 9.5, such as Android Studio Rabbit 2.
- From the SDK Manager: Android SDK Platform 36, NDK 28.2.13676358 and CMake. Android Studio offers to install what is missing.
- The first build downloads Gradle and the Android Gradle plugin.

## Building an app

Open this directory, `android`, in Android Studio (not the root of the repository), wait for the Gradle sync and press Run with a device or an emulator selected.

For an APK to copy to a device, use the Build menu of Android Studio, or in this directory:

```sh
./gradlew assembleDebug          # Windows: gradlew.bat assembleDebug
```

The result is `app/build/outputs/apk/debug/app-debug.apk`. On the command line, Gradle needs JDK 17 or later and the location of the SDK, in the variable `ANDROID_HOME` or in `local.properties` (which Android Studio writes).

A debug APK is signed with a key of the build machine. To publish the app, create a signed release with *Generate Signed App Bundle or APK* in Android Studio, and keep the key outside the repository. The application ID is `io.github.hotege.hexreclaim`; change it before the first release if another one is wanted, as it cannot be changed afterwards.

## Playing

- Tap an empty cell to place a piece.
- Tap one of your pieces to select it, then tap a lit cell or a dot to sweep. The number on a dot is how many cells the sweep claims.
- **Claim here** claims just the cell of the selected piece, if the piece is blocked in some direction.
- A tap anywhere else only drops the selection.
- **Undo** takes back one move with two players. Against the computer it goes back to your last turn.

A new installation starts a game against the computer on radius 3 with 4 pieces each, the person moving first and 2 seconds for the computer per move. The game is saved when the app is left.

## Files

| Path | Contents |
|---|---|
| `app/src/main/cpp/CMakeLists.txt` | Native build; adds the library through the `CMakeLists.txt` in the root |
| `app/src/main/cpp/hexreclaim_jni.c` | JNI functions |
| `.../hexreclaim/NativeLib.java` | Their Java declarations |
| `.../hexreclaim/Game.java` | A game kept by the library |
| `.../hexreclaim/Session.java` | Taps, selection, undo, saving |
| `.../hexreclaim/ComputerPlayer.java` | Timed tree search that can be cancelled |
| `.../hexreclaim/HexLayout.java` | Cells on the screen |
| `.../hexreclaim/BoardView.java`, `MainActivity.java` | The interface; the only classes that use Android |
| `hosttest/` | Tests that run without Android |

The computer searches one tree with up to 4 threads, in 32 MiB for the tree and 8 MiB for the transposition table. The app is built with the default `HR_MAX_RADIUS`, so boards go up to radius 8; on a phone the cells of the largest boards are small.

## Tests

```sh
sh hosttest/run.sh               # Linux or macOS, with a JDK, CMake and a C compiler
```

It builds the native library for the computer it runs on, with the CMake script of the app, and tests the JNI functions against a second implementation of the rules, taps and undo, saving, the geometry of the board and the computer player.

## What has not been verified

The project has **not been built with the Android Gradle plugin or the NDK, and the app has not run on a device or an emulator**. Checked so far, on Linux: `hosttest/run.sh`, also with AddressSanitizer and UndefinedBehaviorSanitizer; resources and manifest with `aapt2`, and the Java classes with `javac`, against the Android library of API level 23 only.
