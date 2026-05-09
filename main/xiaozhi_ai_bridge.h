#pragma once

#ifdef __cplusplus
extern "C" {
#endif

// Call this from XiaoZhi AI (ASR/NLU) callback when you receive recognized text.
// If the text contains "采集舌苔信息", it will trigger a photo capture + upload.
void xiaozhi_ai_on_text(const char *text);

#ifdef __cplusplus
}
#endif
