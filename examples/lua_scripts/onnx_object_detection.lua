-- ONNX object detection example
-- Loads a local YOLOv5/v8 ONNX detection model via vision.aiSetupLocal (requires a WINGMAN_ENABLE_ML build);
-- the aiLocate/aiElements entries automatically route to local inference and return the same shapes as the HTTP provider:
-- when aiLocate hits, it returns {found, x, y, w, h, confidence, label}.

local wingman = require("wingman")

print("=== Wingman ONNX Object Detection Example ===")

local MODEL_PATH = "scripts/models/yolov8n.onnx"

-- io disabled in the sandbox: use wingman.file.exists for file existence
local function checkModelExists()
    return wingman.file.exists(MODEL_PATH)
end

local function main()
    if not checkModelExists() then
        print("Error: model file not found: " .. MODEL_PATH)
        print("Conversion command: yolo export model=yolov8n.pt format=onnx")
        return
    end

    -- Switch to the local ONNX detection provider (mutually exclusive with aiSetup's HTTP provider; always returns false without the ML build)
    print("Loading the local detection model: " .. MODEL_PATH)
    local ok = wingman.vision.aiSetupLocal({
        modelPath = MODEL_PATH,
        labels = { "person", "button", "input" },  -- classId->name, adjust to the model's actual classes
        minConfidence = 0.5
    })
    if not ok then
        print("Error: failed to load the model")
        print("Check WINGMAN_ENABLE_ML, the onnxruntime dependency, and the model path")
        return
    end

    print("Local detection provider ready")
    print("provider status: " .. wingman.json.encode(wingman.vision.aiSetupStatus(), 2))

    -- aiLocate: locate a single target by description; on a hit returns {found, x, y, w, h, confidence, label}
    local box = wingman.vision.aiLocate("person")
    if box.found then
        print(string.format("Located %s: (%d, %d) %dx%d, confidence %.2f",
            box.label, box.x, box.y, box.w, box.h, box.confidence))

        -- Click the target center
        wingman.input.click(box.x + box.w / 2, box.y + box.h / 2)
    else
        print("Target not located: " .. tostring(box.error))
    end

    -- aiElements: recognize interactive elements in batch, returns {found, elements:[{label,x,y,w,h,confidence}]}
    local page = wingman.vision.aiElements("")
    if page.found then
        print(string.format("Recognized %d elements:", #page.elements))
        for i, el in ipairs(page.elements) do
            print(string.format("  [%d] %s (%d, %d) %dx%d, confidence %.2f",
                i, el.label, el.x, el.y, el.w, el.h, el.confidence))
        end
    else
        print("No elements recognized: " .. tostring(page.error))
    end

    print("Note: local inference uses simple resize preprocessing (no letterbox), so detection boxes shift systematically on screens with extreme aspect ratios.")
end

main()