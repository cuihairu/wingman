// Thin layer of MSVC auto-link directives: #pragma comment(lib) is an
// MSVC translation-unit-level directive and must not enter the common layer
// (the platform boundary guard forbids _WIN32 macros). The two directives
// formerly scattered across ml.cpp/ocr.cpp are converged here; the tier
// conditions match CMakeLists (the lib is only on the link path when the
// corresponding WINGMAN_ENABLE_ML / WINGMAN_ENABLE_OCR tier is on). When a
// tier is off, no directive is emitted, avoiding LNK1104 for a lib that is
// not installed. On non-Windows platforms CMake's target_link_libraries
// provides the same set of libraries and this file is not compiled (CMake win
// source list).
#ifdef _WIN32
#ifdef WINGMAN_ENABLE_ML
#pragma comment(lib, "onnxruntime")
#endif
#ifdef WINGMAN_ENABLE_OCR
#pragma comment(lib, "tesseract51.lib")
#endif
#endif
