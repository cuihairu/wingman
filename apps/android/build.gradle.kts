// Wingman Android Agent root build script (A1, docs/android-agent-design.md §6)
plugins {
    // AGP 8.7.3: 8.5.x's readCmakeFileApiReply has a parse crash (NPE) on the File API
    // reply produced with the vcpkg toolchain; the path was rewritten in 8.7 (docs §6.2)
    id("com.android.application") version "8.7.3" apply false
    id("org.jetbrains.kotlin.android") version "2.0.20" apply false
}
