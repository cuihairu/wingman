#include <gtest/gtest.h>
#include "wingman/ml.hpp"
#include "wingman/screen.hpp"
#include "script/modules/module_helpers.hpp"
#include <cstring>

using namespace wingman;
using namespace wingman::script;

// ========== TensorDataType Enum ==========

TEST(TensorDataTypeTest, EnumValues) {
    EXPECT_EQ(static_cast<int>(TensorDataType::FLOAT32), 0);
    EXPECT_EQ(static_cast<int>(TensorDataType::FLOAT64), 1);
    EXPECT_EQ(static_cast<int>(TensorDataType::INT8), 2);
    EXPECT_EQ(static_cast<int>(TensorDataType::INT16), 3);
    EXPECT_EQ(static_cast<int>(TensorDataType::INT32), 4);
    EXPECT_EQ(static_cast<int>(TensorDataType::INT64), 5);
    EXPECT_EQ(static_cast<int>(TensorDataType::UINT8), 6);
    EXPECT_EQ(static_cast<int>(TensorDataType::UINT16), 7);
    EXPECT_EQ(static_cast<int>(TensorDataType::UINT32), 8);
    EXPECT_EQ(static_cast<int>(TensorDataType::UINT64), 9);
    EXPECT_EQ(static_cast<int>(TensorDataType::BOOL), 10);
}

// ========== TensorData ==========

TEST(TensorDataTest, ElementCount1D) {
    TensorData td;
    td.shape = {10};
    td.dataType = TensorDataType::FLOAT32;
    EXPECT_EQ(td.elementCount(), 10u);
}

TEST(TensorDataTest, ElementCount2D) {
    TensorData td;
    td.shape = {3, 4};
    td.dataType = TensorDataType::FLOAT32;
    EXPECT_EQ(td.elementCount(), 12u);
}

TEST(TensorDataTest, ElementCount4D) {
    TensorData td;
    td.shape = {1, 3, 224, 224};
    td.dataType = TensorDataType::FLOAT32;
    EXPECT_EQ(td.elementCount(), 1u * 3 * 224 * 224);
}

TEST(TensorDataTest, ByteSizeFloat32) {
    TensorData td;
    td.shape = {4};
    td.dataType = TensorDataType::FLOAT32;
    EXPECT_EQ(td.byteSize(), 16u);  // 4 * 4 bytes
}

TEST(TensorDataTest, ByteSizeFloat64) {
    TensorData td;
    td.shape = {2};
    td.dataType = TensorDataType::FLOAT64;
    EXPECT_EQ(td.byteSize(), 16u);  // 2 * 8 bytes
}

TEST(TensorDataTest, ByteSizeInt32) {
    TensorData td;
    td.shape = {3};
    td.dataType = TensorDataType::INT32;
    EXPECT_EQ(td.byteSize(), 12u);  // 3 * 4 bytes
}

TEST(TensorDataTest, ByteSizeInt64) {
    TensorData td;
    td.shape = {2};
    td.dataType = TensorDataType::INT64;
    EXPECT_EQ(td.byteSize(), 16u);  // 2 * 8 bytes
}

TEST(TensorDataTest, ByteSizeUint8) {
    TensorData td;
    td.shape = {10};
    td.dataType = TensorDataType::UINT8;
    EXPECT_EQ(td.byteSize(), 10u);  // 10 * 1 byte
}

// ========== Tensor Helper Functions ==========

TEST(TensorTest, CreateFloat32) {
    auto tensor = Tensor::createFloat32({2, 3}, {1.0f, 2.0f, 3.0f, 4.0f, 5.0f, 6.0f});
    EXPECT_EQ(tensor.dataType, TensorDataType::FLOAT32);
    EXPECT_EQ(tensor.shape.size(), 2u);
    EXPECT_EQ(tensor.shape[0], 2);
    EXPECT_EQ(tensor.shape[1], 3);
    EXPECT_EQ(tensor.data.size(), 6u * sizeof(float));

    const float* data = reinterpret_cast<const float*>(tensor.data.data());
    EXPECT_FLOAT_EQ(data[0], 1.0f);
    EXPECT_FLOAT_EQ(data[5], 6.0f);
}

TEST(TensorTest, CreateInt32) {
    auto tensor = Tensor::createInt32({3}, {10, 20, 30});
    EXPECT_EQ(tensor.dataType, TensorDataType::INT32);
    EXPECT_EQ(tensor.shape.size(), 1u);
    EXPECT_EQ(tensor.shape[0], 3);
    EXPECT_EQ(tensor.data.size(), 3u * sizeof(int32_t));

    const int32_t* data = reinterpret_cast<const int32_t*>(tensor.data.data());
    EXPECT_EQ(data[0], 10);
    EXPECT_EQ(data[2], 30);
}

TEST(TensorTest, FromImage) {
    // 2x2 RGB image
    uint8_t imageData[] = {
        100, 150, 200,   // pixel 0: B=100, G=150, R=200
        50,  75,  25,    // pixel 1: B=50, G=75, R=25
        200, 100, 50,    // pixel 2: B=200, G=100, R=50
        128, 128, 128    // pixel 3: B=128, G=128, R=128
    };

    auto tensor = Tensor::fromImage(imageData, 2, 2);
    EXPECT_EQ(tensor.dataType, TensorDataType::FLOAT32);
    EXPECT_EQ(tensor.shape.size(), 4u);
    EXPECT_EQ(tensor.shape[0], 1);
    EXPECT_EQ(tensor.shape[1], 3);  // CHW channels
    EXPECT_EQ(tensor.shape[2], 2);  // height
    EXPECT_EQ(tensor.shape[3], 2);  // width
}

// ========== InferenceResult ==========

TEST(InferenceResultTest, DefaultConstruction) {
    InferenceResult result{};
    EXPECT_FALSE(result.success);
    EXPECT_TRUE(result.error.empty());
    EXPECT_TRUE(result.outputs.empty());
    EXPECT_DOUBLE_EQ(result.inferenceTimeMs, 0.0);
}

// ========== ModelEngine (Stub) ==========

TEST(ModelEngineTest, ConstructionDoesNotCrash) {
    EXPECT_NO_THROW(ModelEngine engine);
}

TEST(ModelEngineTest, InitialState) {
    ModelEngine engine;
    EXPECT_FALSE(engine.isModelLoaded());
}

TEST(ModelEngineTest, LoadModelReturnsFalseStub) {
    ModelEngine engine;
    EXPECT_FALSE(engine.loadModel("nonexistent.onnx"));
    EXPECT_FALSE(engine.isModelLoaded());
}

TEST(ModelEngineTest, UnloadModelDoesNotCrash) {
    ModelEngine engine;
    EXPECT_NO_THROW(engine.unloadModel());
}

TEST(ModelEngineTest, GetInputInfoEmpty) {
    ModelEngine engine;
    EXPECT_TRUE(engine.getInputInfo().empty());
}

TEST(ModelEngineTest, GetOutputInfoEmpty) {
    ModelEngine engine;
    EXPECT_TRUE(engine.getOutputInfo().empty());
}

TEST(ModelEngineTest, RunReturnsFailureStub) {
    ModelEngine engine;
    TensorData input = Tensor::createFloat32({1, 3}, {1.0f, 2.0f, 3.0f});

    auto result = engine.run("input", input);
    EXPECT_FALSE(result.success);
    EXPECT_FALSE(result.error.empty());
}

TEST(ModelEngineTest, RunMapReturnsFailureStub) {
    ModelEngine engine;
    TensorData input = Tensor::createFloat32({1, 3}, {1.0f, 2.0f, 3.0f});

    auto result = engine.run({{"input", input}});
    EXPECT_FALSE(result.success);
}

TEST(ModelEngineTest, GetAvailableExecutionProviders) {
    auto providers = ModelEngine::getAvailableExecutionProviders();
    EXPECT_FALSE(providers.empty());
    EXPECT_EQ(providers[0], "cpu");
}

// ========== ModelHelpers (unloaded-engine guard paths) ==========

TEST(ModelHelpersTest, ClassifyImageWithUnloadedEngineReturnsEmpty) {
    ModelEngine engine;
    uint8_t img[] = {0, 0, 0};
    auto [label, confidence] = ModelHelpers::classifyImage(engine, "input", img, 1, 1);
    EXPECT_TRUE(label.empty());
    EXPECT_FLOAT_EQ(confidence, 0.0f);
}

TEST(ModelHelpersTest, DetectObjectsWithUnloadedEngineReturnsEmpty) {
    // An engine with no model loaded is guarded at the detectObjects entry
    // (the real inference path depends on a model file and is out of scope here)
    ModelEngine engine;
    uint8_t img[] = {0, 0, 0};
    auto detections = ModelHelpers::detectObjects(engine, "input", img, 1, 1);
    EXPECT_TRUE(detections.empty());
}

// ========== TensorData Edge Cases ==========

TEST(TensorDataTest, EmptyShapeElementCount) {
    // empty shape => product of no dimensions = 1
    TensorData td;
    td.shape = {};
    td.dataType = TensorDataType::FLOAT32;
    EXPECT_EQ(td.elementCount(), 1u);
}

TEST(TensorDataTest, ByteSizeInt8) {
    TensorData td;
    td.shape = {8};
    td.dataType = TensorDataType::INT8;
    EXPECT_EQ(td.byteSize(), 8u);  // 8 * 1 byte
}

TEST(TensorDataTest, ByteSizeBool) {
    TensorData td;
    td.shape = {5};
    td.dataType = TensorDataType::BOOL;
    EXPECT_EQ(td.byteSize(), 5u);  // 5 * 1 byte
}

TEST(TensorDataTest, ByteSizeInt16) {
    TensorData td;
    td.shape = {4};
    td.dataType = TensorDataType::INT16;
    EXPECT_EQ(td.byteSize(), 8u);  // 4 * 2 bytes
}

TEST(TensorDataTest, ByteSizeUint16) {
    TensorData td;
    td.shape = {3};
    td.dataType = TensorDataType::UINT16;
    EXPECT_EQ(td.byteSize(), 6u);  // 3 * 2 bytes
}

TEST(TensorDataTest, ByteSizeUint32) {
    TensorData td;
    td.shape = {5};
    td.dataType = TensorDataType::UINT32;
    EXPECT_EQ(td.byteSize(), 20u);  // 5 * 4 bytes
}

TEST(TensorDataTest, ByteSizeUint64) {
    TensorData td;
    td.shape = {3};
    td.dataType = TensorDataType::UINT64;
    EXPECT_EQ(td.byteSize(), 24u);  // 3 * 8 bytes
}

TEST(TensorDataTest, ByteSizeDefaultCase) {
    // Test with an out-of-range value to hit the default branch
    TensorData td;
    td.shape = {4};
    td.dataType = static_cast<TensorDataType>(99);
    EXPECT_EQ(td.byteSize(), 16u);  // 4 * 4 (default elemSize)
}

// ========== Tensor Edge Cases ==========

TEST(TensorTest, CreateFloat32EmptyData) {
    auto tensor = Tensor::createFloat32({0}, {});
    EXPECT_EQ(tensor.dataType, TensorDataType::FLOAT32);
    EXPECT_EQ(tensor.shape.size(), 1u);
    EXPECT_EQ(tensor.shape[0], 0);
    EXPECT_TRUE(tensor.data.empty());
}

TEST(TensorTest, CreateInt32EmptyData) {
    auto tensor = Tensor::createInt32({0}, {});
    EXPECT_EQ(tensor.dataType, TensorDataType::INT32);
    EXPECT_EQ(tensor.shape.size(), 1u);
    EXPECT_EQ(tensor.shape[0], 0);
    EXPECT_TRUE(tensor.data.empty());
}

TEST(TensorTest, FromImage1x1) {
    // 1x1 RGB image: single pixel R=255, G=128, B=0
    uint8_t imageData[] = {0, 128, 255};  // BGR in memory
    auto tensor = Tensor::fromImage(imageData, 1, 1);
    EXPECT_EQ(tensor.dataType, TensorDataType::FLOAT32);
    EXPECT_EQ(tensor.shape.size(), 4u);
    EXPECT_EQ(tensor.shape[0], 1);
    EXPECT_EQ(tensor.shape[1], 3);
    EXPECT_EQ(tensor.shape[2], 1);
    EXPECT_EQ(tensor.shape[3], 1);
    EXPECT_EQ(tensor.data.size(), 3u * sizeof(float));
}

// ========== InferenceResult Extended ==========

TEST(InferenceResultTest, SuccessWithOutputs) {
    InferenceResult result;
    result.success = true;
    result.inferenceTimeMs = 12.5;

    ModelOutput output;
    output.name = "probabilities";
    output.tensor = Tensor::createFloat32({1, 3}, {0.1f, 0.7f, 0.2f});
    result.outputs.push_back(output);

    EXPECT_TRUE(result.success);
    EXPECT_EQ(result.outputs.size(), 1u);
    EXPECT_EQ(result.outputs[0].name, "probabilities");
    EXPECT_EQ(result.outputs[0].tensor.elementCount(), 3u);
    EXPECT_DOUBLE_EQ(result.inferenceTimeMs, 12.5);
}

// ========== ModelHelpers::segment (not implemented) ==========

TEST(ModelHelpersTest, SegmentNotImplementedReturnsEmptyBitmap) {
    // Segmentation decode is not implemented: report an honest error and return an empty bitmap, no silent fallback
    ModelEngine engine;
    uint8_t img[] = {128, 128, 128};
    Bitmap bm(0, 0);
    EXPECT_NO_THROW(bm = ModelHelpers::segment(engine, "input", img, 1, 1));
    EXPECT_EQ(bm.getWidth(), 0);
    EXPECT_EQ(bm.getHeight(), 0);
}

// ========== Execution Provider Extended ==========

TEST(ModelEngineTest, MultipleExecutionProvidersReturned) {
    auto providers = ModelEngine::getAvailableExecutionProviders();
    // Stub always returns at least {"cpu"}
    EXPECT_GE(providers.size(), 1u);
    // Verify "cpu" is present
    bool hasCpu = false;
    for (const auto& p : providers) {
        if (p == "cpu") hasCpu = true;
    }
    EXPECT_TRUE(hasCpu);
}

// ========== Tensor ↔ ScriptValue conversion (module_helpers) ==========

namespace {

ScriptValue makeTensorSpec(const std::string& name, std::vector<ScriptValue> data,
                           ScriptValue shape = ScriptValue::null(),
                           const std::string& dtype = "") {
    std::unordered_map<std::string, ScriptValue> obj;
    obj["name"] = ScriptValue::fromString(name);
    obj["data"] = ScriptValue::fromArray(std::move(data));
    if (!shape.isNull()) obj["shape"] = shape;
    if (!dtype.empty()) obj["dtype"] = ScriptValue::fromString(dtype);
    return ScriptValue::fromObject(std::move(obj));
}

} // anonymous namespace

TEST(TensorConversionTest, TypeFromString) {
    TensorDataType type = TensorDataType::FLOAT32;
    EXPECT_TRUE(wingman::script::modules::tensorTypeFromString("float32", type));
    EXPECT_EQ(type, TensorDataType::FLOAT32);
    EXPECT_TRUE(wingman::script::modules::tensorTypeFromString("int64", type));
    EXPECT_EQ(type, TensorDataType::INT64);
    EXPECT_TRUE(wingman::script::modules::tensorTypeFromString("uint8", type));
    EXPECT_EQ(type, TensorDataType::UINT8);
    EXPECT_TRUE(wingman::script::modules::tensorTypeFromString("bool", type));
    EXPECT_EQ(type, TensorDataType::BOOL);
    EXPECT_FALSE(wingman::script::modules::tensorTypeFromString("bfloat16", type));
    EXPECT_FALSE(wingman::script::modules::tensorTypeFromString("", type));
}

TEST(TensorConversionTest, ElementSize) {
    using namespace wingman::script::modules;
    EXPECT_EQ(tensorElementSize(TensorDataType::FLOAT32), 4u);
    EXPECT_EQ(tensorElementSize(TensorDataType::FLOAT64), 8u);
    EXPECT_EQ(tensorElementSize(TensorDataType::INT8), 1u);
    EXPECT_EQ(tensorElementSize(TensorDataType::INT64), 8u);
    EXPECT_EQ(tensorElementSize(TensorDataType::BOOL), 1u);
    EXPECT_EQ(tensorElementSize(static_cast<TensorDataType>(99)), 0u);
}

TEST(TensorConversionTest, FromScriptValueDefaultsToFloat32And1DShape) {
    using namespace wingman::script::modules;
    TensorData tensor;
    std::string error;
    ASSERT_TRUE(tensorFromScriptValue(
        makeTensorSpec("in", {ScriptValue::fromFloat(1.5), ScriptValue::fromInt(2)}),
        tensor, error)) << error;

    EXPECT_EQ(tensor.dataType, TensorDataType::FLOAT32);
    ASSERT_EQ(tensor.shape.size(), 1u);
    EXPECT_EQ(tensor.shape[0], 2);  // default shape = [len(data)]
    ASSERT_EQ(tensor.data.size(), 2u * sizeof(float));

    float value = 0.0f;
    std::memcpy(&value, tensor.data.data(), sizeof(value));
    EXPECT_FLOAT_EQ(value, 1.5f);
    std::memcpy(&value, tensor.data.data() + sizeof(value), sizeof(value));
    EXPECT_FLOAT_EQ(value, 2.0f);  // Int input converted according to dtype
}

TEST(TensorConversionTest, FromScriptValueWithShapeAndDtype) {
    using namespace wingman::script::modules;
    TensorData tensor;
    std::string error;
    ASSERT_TRUE(tensorFromScriptValue(
        makeTensorSpec("in",
                       {ScriptValue::fromInt(10), ScriptValue::fromInt(20), ScriptValue::fromInt(30)},
                       ScriptValue::fromArray({ScriptValue::fromInt(1), ScriptValue::fromInt(3)}),
                       "int32"),
        tensor, error)) << error;

    EXPECT_EQ(tensor.dataType, TensorDataType::INT32);
    ASSERT_EQ(tensor.shape.size(), 2u);
    EXPECT_EQ(tensor.shape[0], 1);
    EXPECT_EQ(tensor.shape[1], 3);
    ASSERT_EQ(tensor.data.size(), 3u * sizeof(int32_t));

    int32_t value = 0;
    std::memcpy(&value, tensor.data.data() + 2 * sizeof(int32_t), sizeof(value));
    EXPECT_EQ(value, 30);
}

TEST(TensorConversionTest, FromScriptValueRejectsInvalidSpecs) {
    using namespace wingman::script::modules;
    TensorData tensor;
    std::string error;

    EXPECT_FALSE(tensorFromScriptValue(ScriptValue::fromInt(1), tensor, error));
    EXPECT_FALSE(tensorFromScriptValue(ScriptValue::fromObject({}), tensor, error));
    EXPECT_FALSE(tensorFromScriptValue(
        makeTensorSpec("in", {}), tensor, error));  // empty data
    EXPECT_FALSE(tensorFromScriptValue(
        makeTensorSpec("in", {ScriptValue::fromFloat(1.0)}, ScriptValue::null(), "bfloat16"),
        tensor, error));  // unknown dtype
    EXPECT_FALSE(tensorFromScriptValue(
        makeTensorSpec("in", {ScriptValue::fromFloat(1.0)}, ScriptValue::fromInt(4)),
        tensor, error));  // shape is not an array
}

TEST(TensorConversionTest, BoolAndInt8Roundtrip) {
    using namespace wingman::script::modules;

    TensorData tensor;
    std::string error;
    ASSERT_TRUE(tensorFromScriptValue(
        makeTensorSpec("flags",
                       {ScriptValue::fromInt(1), ScriptValue::fromInt(0)},
                       ScriptValue::null(), "bool"),
        tensor, error)) << error;
    ASSERT_EQ(tensor.data.size(), 2u);
    EXPECT_EQ(tensor.data[0], 1u);
    EXPECT_EQ(tensor.data[1], 0u);

    const auto flag = tensorElementToScriptValue(tensor, 0);
    ASSERT_TRUE(flag.isBool());
    EXPECT_TRUE(flag.asBool());
}

TEST(TensorConversionTest, ModelOutputToScriptValue) {
    using namespace wingman::script::modules;
    ModelOutput output;
    output.name = "probabilities";
    output.tensor = Tensor::createFloat32({1, 3}, {0.1f, 0.7f, 0.2f});

    const auto value = modelOutputToScriptValue(output);
    ASSERT_TRUE(value.isObject());

    const auto* name = value.get("name");
    ASSERT_NE(name, nullptr);
    EXPECT_EQ(name->asString(), "probabilities");

    const auto* shape = value.get("shape");
    ASSERT_NE(shape, nullptr);
    ASSERT_TRUE(shape->isArray());
    ASSERT_EQ(shape->size(), 2u);
    EXPECT_EQ(shape->at(0).asInt(), 1);
    EXPECT_EQ(shape->at(1).asInt(), 3);

    const auto* data = value.get("data");
    ASSERT_NE(data, nullptr);
    ASSERT_TRUE(data->isArray());
    ASSERT_EQ(data->size(), 3u);
    EXPECT_FLOAT_EQ(static_cast<float>(data->at(0).asFloat()), 0.1f);
    EXPECT_FLOAT_EQ(static_cast<float>(data->at(1).asFloat()), 0.7f);
    EXPECT_FLOAT_EQ(static_cast<float>(data->at(2).asFloat()), 0.2f);
}

TEST(TensorConversionTest, ModelOutputInt32DecodesToInts) {
    using namespace wingman::script::modules;
    ModelOutput output;
    output.name = "classes";
    output.tensor = Tensor::createInt32({4}, {7, 8, 9, -1});

    const auto value = modelOutputToScriptValue(output);
    const auto* data = value.get("data");
    ASSERT_NE(data, nullptr);
    ASSERT_EQ(data->size(), 4u);
    EXPECT_EQ(data->at(0).asInt(), 7);
    EXPECT_EQ(data->at(3).asInt(), -1);
}

// ========== YOLO output decoding and NMS (pure detection post-processing functions) ==========
//
// decodeYoloOutput/nmsBoxes compile in all configurations (no onnxruntime
// session dependency) and are verified directly with synthetic tensors; the
// real inference path of detectObjects depends on a model file and is out of
// gate scope (same convention as the HTTP provider in vision_ai_test).

TEST(YoloDecodeTest, RejectsNonFloat32OrBadShape) {
    TensorData nonFloat;
    nonFloat.dataType = TensorDataType::INT32;
    nonFloat.shape = {1, 2, 3};
    EXPECT_TRUE(ModelHelpers::decodeYoloOutput(nonFloat, 0.5f).empty());
    EXPECT_TRUE(ModelHelpers::decodeYoloOutput(
                    Tensor::createFloat32({1, 2}, {0.0f}), 0.5f)
                    .empty()); // 2D, not [1,N,K]
    EXPECT_TRUE(ModelHelpers::decodeYoloOutput(
                    Tensor::createFloat32({2, 2, 3}, {0.0f}), 0.5f)
                    .empty()); // batch dimension is not 1
}

TEST(YoloDecodeTest, DecodesV5LayoutWithObjTimesClassConfidence) {
    // [1,100,7]: v5 layout N=100 > stride=7; first candidate cx,cy,w,h,obj,cls0,cls1
    // obj=0.9 * cls1=0.8 -> 0.72; all other candidates are zero and filtered out
    std::vector<float> data(100 * 7, 0.0f);
    data[0] = 50.0f; data[1] = 60.0f; data[2] = 20.0f; data[3] = 10.0f;
    data[4] = 0.9f; data[5] = 0.1f; data[6] = 0.8f;
    const auto dets =
        ModelHelpers::decodeYoloOutput(Tensor::createFloat32({1, 100, 7}, data), 0.5f);
    ASSERT_EQ(dets.size(), 1u);
    EXPECT_FLOAT_EQ(dets[0].x, 40.0f); // cx - w/2
    EXPECT_FLOAT_EQ(dets[0].y, 55.0f); // cy - h/2
    EXPECT_FLOAT_EQ(dets[0].width, 20.0f);
    EXPECT_FLOAT_EQ(dets[0].height, 10.0f);
    EXPECT_EQ(dets[0].classId, 1);
    EXPECT_FLOAT_EQ(dets[0].confidence, 0.72f);
}

TEST(YoloDecodeTest, DecodesV8LayoutWithoutObjectness) {
    // [1,6,10]: v8 layout 4+C=6 channels, N=10 > channel dimension; channels 4/5
    // are cls scores (CHW layout). Candidate 0: cls1=0.8 hits; candidate 7:
    // cx=40, cy=50, cls1=0.7 hits
    std::vector<float> data(6 * 10, 0.0f);
    auto at = [&data](int64_t ch, int64_t i) -> float& { return data[ch * 10 + i]; };
    at(0, 0) = 50.0f; at(1, 0) = 60.0f; at(2, 0) = 20.0f; at(3, 0) = 10.0f;
    at(5, 0) = 0.8f;
    at(0, 7) = 40.0f; at(1, 7) = 50.0f; at(2, 7) = 20.0f; at(3, 7) = 10.0f;
    at(5, 7) = 0.7f;
    const auto dets =
        ModelHelpers::decodeYoloOutput(Tensor::createFloat32({1, 6, 10}, data), 0.5f);
    ASSERT_EQ(dets.size(), 2u);
    EXPECT_EQ(dets[0].classId, 1);
    EXPECT_FLOAT_EQ(dets[0].confidence, 0.8f);
    EXPECT_FLOAT_EQ(dets[1].x, 30.0f); // cx - w/2
    EXPECT_FLOAT_EQ(dets[1].y, 45.0f);
    EXPECT_FLOAT_EQ(dets[1].confidence, 0.7f);
}

TEST(YoloDecodeTest, FiltersBelowConfidenceThreshold) {
    std::vector<float> data(100 * 7, 0.0f);
    data[0] = 50.0f; data[1] = 60.0f; data[2] = 20.0f; data[3] = 10.0f;
    data[4] = 0.9f; data[5] = 0.3f; data[6] = 0.3f; // obj×cls = 0.27 < 0.5
    EXPECT_TRUE(ModelHelpers::decodeYoloOutput(
                    Tensor::createFloat32({1, 100, 7}, data), 0.5f)
                    .empty());
}

TEST(YoloDecodeTest, AmbiguousShapeReturnsEmpty) {
    // Square [1,7,7]: neither v5 nor v8 discrimination applies (the N dimension and class dimension are indistinguishable)
    EXPECT_TRUE(ModelHelpers::decodeYoloOutput(
                    Tensor::createFloat32({1, 7, 7}, std::vector<float>(49, 0.5f)),
                    0.5f)
                    .empty());
    // Single candidate [1,1,7]: v5 discrimination requires N > stride, likewise undecidable
    EXPECT_TRUE(ModelHelpers::decodeYoloOutput(
                    Tensor::createFloat32({1, 1, 7}, std::vector<float>(7, 0.5f)),
                    0.5f)
                    .empty());
}

TEST(NmsTest, SuppressesOverlapKeepsHighestConfidence) {
    std::vector<ModelHelpers::Detection> dets = {
        {10, 10, 20, 20, 0, 0.9f},
        {12, 12, 20, 20, 0, 0.8f}, // high IoU with the first box -> suppressed
        {100, 100, 20, 20, 1, 0.7f}, // no overlap -> kept
    };
    const auto kept = ModelHelpers::nmsBoxes(dets, 0.45f);
    ASSERT_EQ(kept.size(), 2u);
    EXPECT_FLOAT_EQ(kept[0].confidence, 0.9f);
    EXPECT_FLOAT_EQ(kept[1].confidence, 0.7f);
}

TEST(NmsTest, KeepsDisjointBoxesRegardlessOfOrder) {
    std::vector<ModelHelpers::Detection> dets = {
        {0, 0, 10, 10, 0, 0.5f},
        {50, 50, 10, 10, 1, 0.4f},
        {100, 100, 10, 10, 2, 0.3f},
    };
    const auto kept = ModelHelpers::nmsBoxes(dets, 0.45f);
    EXPECT_EQ(kept.size(), 3u);
}

TEST(NmsTest, BorderTouchingBoxesAreKept) {
    // IoU=0 (touching edges only) does not count as overlap
    std::vector<ModelHelpers::Detection> dets = {
        {0, 0, 10, 10, 0, 0.9f},
        {10, 0, 10, 10, 0, 0.8f},
    };
    const auto kept = ModelHelpers::nmsBoxes(dets, 0.45f);
    EXPECT_EQ(kept.size(), 2u);
}
