# RRM Space - Developed by Rakib Rafi Music
## Build on your PC
Install Visual Studio 2022 (Desktop development with C++), CMake and Git, then:

    cmake -B build
    cmake --build build --config Release

Copy `build/RRMSpace_artefacts/Release/VST3/RRM Space.vst3` to `C:\Program Files\Common Files\VST3\`.

## Or build online
Upload this folder to a GitHub repository (keep the .github folder), open Actions, run "Build VST3", download the artifact.

JUCE has its own license terms; check them before distributing.
