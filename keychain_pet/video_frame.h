```cpp
#pragma once
// ============================================================
// RoboPet 7단계 모듈: 무음 미니 영상(움짤) 루프 액자 (MODE_VIDEO)
//   - 120x140 RGB565 프레임 -> PSRAM 고속 캐싱 -> 240x280 2배 확대 재생
//   - 최대 2개 영상 슬롯(/video_0.rpv, /video_1.rpv), 클립당 최대 95프레임
// 위치: keychain_pet/video_frame.h
// ============================================================

static const int VF_MAX_SLOTS   = 2;
static const int VF_W           = 120;
static const int VF_H           = 140;
static const size_t VF_FRAME_PX = VF_W * VF_H;
static const size_t VF_FRAME_BYTES = VF_FRAME_PX * 2;
static const int VF_MAX_FRAMES  = 95;

static bool vfExists[VF_MAX_SLOTS] = { false, false };
static int vfSlotCount = 0;
static int vfCurSlot   = -1;

static uint16_t* vfPsramBuf = nullptr;
static int vfFrameCount = 0;
static int vfCurFrame   = 0;
static int vfFps        = 10;
static uint8_t vfSpeedIdx = 1; // 0: 0.7x, 1: 1.0x, 2: 1.5x
static bool vfPlaying   = true;

static unsigned long vfNextFrameMs = 0;
static unsigned long vfHudUntilMs  = 0;

static bool vfTouching = false;
static int vfStartX = 0, vfStartY = 0, vfLastX = 0, vfLastY = 0;

// ============================================================
// 메모리 관리 & 파일 로드
// ============================================================
void vfFreeBuffer() {
  if (vfPsramBuf != nullptr) {
    free(vfPsramBuf);
    vfPsramBuf = nullptr;
  }
  vfFrameCount = 0;
  vfCurFrame   = 0;
}

bool vfLoadSlot(int slot) {
  if (!fsReady || slot < 0 || slot >= VF_MAX_SLOTS) return false;

  char path[24];
  snprintf(path, sizeof(path), "/video_%d.rpv", slot);
  if (!FFat.exists(path)) return false;

  File f = FFat.open(path, FILE_READ);
  if (!f || f.size() < (16 + VF_FRAME_BYTES)) {
    if (f) f.close();
    return false;
  }

  uint8_t hdr[16];
  if (f.read(hdr, 16) != 16) {
    f.close();
    return false;
  }

  // 헤더 검증: "RPV1" + width(120) + height(140) + frameCount + fps
  if (hdr[0] != 'R' || hdr[1] != 'P' || hdr[2] != 'V' || hdr[3] != '1') {
    f.close();
    return false;
  }
  uint16_t w   = (uint16_t)hdr[4]  | ((uint16_t)hdr[5]  << 8);
  uint16_t h   = (uint16_t)hdr[6]  | ((uint16_t)hdr[7]  << 8);
  uint16_t cnt = (uint16_t)hdr[8]  | ((uint16_t)hdr[9]  << 8);
  uint16_t fps = (uint16_t)hdr[10] | ((uint16_t)hdr[11] << 8);

  if (w != VF_W || h != VF_H || cnt < 1) {
    f.close();
    return false;
  }
  if (cnt > VF_MAX_FRAMES) cnt = VF_MAX_FRAMES;

  size_t availFrames = (f.size() - 16) / VF_FRAME_BYTES;
  if (availFrames < 1) {
    f.close();
    return false;
  }
  if ((size_t)cnt > availFrames) cnt = (uint16_t)availFrames;

  vfFreeBuffer();

  size_t totalBytes = (size_t)cnt * VF_FRAME_BYTES;
  uint16_t* buf = (uint16_t*)ps_malloc(totalBytes);
  if (buf == nullptr) {
    f.close();
    return false;
  }

  uint8_t* dst = (uint8_t*)buf;
  for (int i = 0; i < (int)cnt; i++) {
    size_t got = f.read(dst + (size_t)i * VF_FRAME_BYTES, VF_FRAME_BYTES);
    if (got != VF_FRAME_BYTES) {
      cnt = (uint16_t)i;
      break;
    }
  }
  f.close();

  if (cnt < 1) {
    free(buf);
    return false;
  }

  vfPsramBuf   = buf;
  vfFrameCount = (int)cnt;
  vfCurFrame   = 0;
  vfFps        = constrain((int)fps, 4, 20);
  vfCurSlot    = slot;
  vfPlaying    = true;
  vfNextFrameMs = millis();
  return true;
}

void vfScanSlots() {
  vfSlotCount = 0;
  int firstValid = -1;
  for (int i = 0; i < VF_MAX_SLOTS; i++) {
    char path[24];
    snprintf(path, sizeof(path), "/video_%d.rpv", i);
    vfExists[i] = false;
    if (fsReady && FFat.exists(path)) {
      File f = FFat.open(path, FILE_READ);
      if (f && f.size() >= (16 + VF_FRAME_BYTES)) {
        uint8_t hdr[4];
        if (f.read(hdr, 4) == 4 && hdr[0] == 'R' && hdr[1] == 'P' && hdr[2] == 'V' && hdr[3] == '1') {
          vfExists[i] = true;
          vfSlotCount++;
          if (firstValid < 0) firstValid = i;
        }
      }
      if (f) f.close();
    }
  }

  if (vfSlotCount == 0) {
    vfFreeBuffer();
    vfCurSlot = -1;
  } else if (vfCurSlot < 0 || !vfExists[vfCurSlot] || vfPsramBuf == nullptr) {
    vfLoadSlot(firstValid);
  }
}

void vfStepSlot(int dir) {
  if (vfSlotCount <= 1) return;
  int idx = (vfCurSlot < 0) ? 0 : vfCurSlot;
  for (int k = 0; k < VF_MAX_SLOTS; k++) {
    idx = (idx + dir + VF_MAX_SLOTS) % VF_MAX_SLOTS;
    if (vfExists[idx]) {
      vfLoadSlot(idx);
      return;
    }
  }
}

void vfInit() {
  vfSpeedIdx = prefs.getUChar("vf_spd", 1) % 3;
}

bool vfIsBlockingDim() {
  return (appMode == MODE_VIDEO && vfPlaying && vfPsramBuf != nullptr && vfFrameCount > 1);
}

// ============================================================
// 프레임 진행 업데이트
// ============================================================
void vfUpdate() {
  if (appMode != MODE_VIDEO || !vfPlaying || vfPsramBuf == nullptr || vfFrameCount <= 1) return;

  unsigned long now = millis();
  if (now < vfNextFrameMs) return;

  float mul = (vfSpeedIdx == 0) ? 0.7f : ((vfSpeedIdx == 2) ? 1.5f : 1.0f);
  float effFps = (float)vfFps * mul;
  if (effFps < 2.0f) effFps = 2.0f;
  if (effFps > 24.0f) effFps = 24.0f;

  unsigned long stepMs = (unsigned long)(1000.0f / effFps);
  vfCurFrame = (vfCurFrame + 1) % vfFrameCount;
  vfNextFrameMs = now + stepMs;
}

// ============================================================
// 터치 처리 (재생/일시정지 · 스와이프 클립 전환 · 배속 · Wi-Fi 업로드)
// ============================================================
void vfHandleTouch(bool nowTouch, int tx, int ty) {
  if (nowTouch && !vfTouching) {
    vfTouching = true; vfStartX = vfLastX = tx; vfStartY = vfLastY = ty;
  } else if (nowTouch && vfTouching) {
    vfLastX = tx; vfLastY = ty;
  } else if (!nowTouch && vfTouching) {
    vfTouching = false;
    int dx = vfLastX - vfStartX;
    int dy = vfLastY - vfStartY;
    bool isTap = (hypotf((float)dx, (float)dy) < 24.0f);

    // 좌상단 <메뉴 버튼
    if (isTap && vfLastX < 76 && vfLastY < 34) {
      appMode = MODE_LAUNCHER;
      sfxSwipe();
      return;
    }

    // 좌우 스와이프 → 클립 #1 <-> #2 전환
    if (!isTap && abs(dx) > 45 && abs(dx) > abs(dy)) {
      if (vfSlotCount > 1) {
        vfStepSlot(dx < 0 ? 1 : -1);
        vfHudUntilMs = millis() + 2600UL;
        sfxSwipe();
      }
      return;
    }

    if (!isTap) return;

    // 영상이 아직 없을 때: Wi-Fi 업로드 열기 버튼
    if (vfSlotCount == 0 || vfPsramBuf == nullptr) {
      if (vfLastY >= 175 && vfLastY <= 230) {
        enterWifiSetupMode();
      }
      return;
    }

    bool hudVisible = (!vfPlaying || millis() < vfHudUntilMs);
    if (hudVisible && vfLastY >= 224) {
      if (vfLastX < 84) {
        vfSpeedIdx = (vfSpeedIdx + 1) % 3;
        prefs.putUChar("vf_spd", vfSpeedIdx);
        vfHudUntilMs = millis() + 2800UL;
        sfxClick();
      } else if (vfLastX < 156) {
        if (vfSlotCount > 1) vfStepSlot(1);
        else vfPlaying = !vfPlaying;
        vfHudUntilMs = millis() + 2800UL;
        sfxClick();
      } else {
        enterWifiSetupMode();
      }
      return;
    }

    // 화면 중앙 탭 → 일시정지 / 재생 토글 + 컨트롤 바 표시
    vfPlaying = !vfPlaying;
    vfNextFrameMs = millis();
    vfHudUntilMs = millis() + 3000UL;
    sfxClick();
  }
}

// ============================================================
// 아이콘 & 영상 화면 렌더링
// ============================================================
void vfDrawAppIcon(int cx, int cy, uint32_t col) {
  canvas.drawRoundRect(cx - 12, cy - 9, 24, 18, 4, col);
  canvas.fillTriangle(cx - 3, cy - 5, cx + 6, cy, cx - 3, cy + 5, col);
  canvas.fillRect(cx - 10, cy - 7, 2, 3, col);
  canvas.fillRect(cx - 10, cy + 4, 2, 3, col);
  canvas.fillRect(cx + 8,  cy - 7, 2, 3, col);
  canvas.fillRect(cx + 8,  cy + 4, 2, 3, col);
}

void vfDrawScreen() {
  if (vfSlotCount == 0 || vfPsramBuf == nullptr || vfFrameCount <= 0) {
    canvas.fillScreen(0x090D18U);
    drawStatusBar(true);
    canvas.setFont(&lgfx::fonts::efontKR_16);
    canvas.setTextDatum(MC_DATUM);
    canvas.setTextColor(0xF472B6U);
    canvas.drawString("무음 미니 영상 액자", 120, 86);

    canvas.setFont(&lgfx::fonts::efontKR_12);
    canvas.setTextColor(0x94A3B8U);
    canvas.drawString("아직 올라간 영상이 없어요!", 120, 118);
    canvas.drawString("Wi-Fi(192.168.4.1) [영상] 탭에서", 120, 138);
    canvas.drawString("갤러리 영상(MP4)을 올려보세요", 120, 156);

    canvas.fillRoundRect(44, 184, 152, 36, 18, 0xDB2777U);
    canvas.setFont(&lgfx::fonts::efontKR_16);
    canvas.setTextColor(TFT_WHITE);
    canvas.drawString("영상 올리기 열기", 120, 202);
    return;
  }

  // 120x140 RGB565 프레임을 240x280으로 고속 2배 확대 출력
  const uint16_t* framePtr = vfPsramBuf + (size_t)vfCurFrame * VF_FRAME_PX;
  uint16_t row240[240];
  for (int y = 0; y < VF_H; y++) {
    const uint16_t* src = framePtr + y * VF_W;
    for (int x = 0; x < VF_W; x++) {
      uint16_t px = src[x];
      row240[x * 2]     = px;
      row240[x * 2 + 1] = px;
    }
    canvas.pushImage(0, y * 2,     240, 1, (const lgfx::rgb565_t*)row240);
    canvas.pushImage(0, y * 2 + 1, 240, 1, (const lgfx::rgb565_t*)row240);
  }

  // 일시정지 상태 또는 HUD 표시 중일 때 컨트롤 오버레이
  if (!vfPlaying || millis() < vfHudUntilMs) {
    drawStatusBar(true);

    if (!vfPlaying) {
      canvas.fillCircle(120, 130, 24, 0x0F172AU);
      canvas.drawCircle(120, 130, 24, 0xF472B6U);
      canvas.fillTriangle(114, 120, 131, 130, 114, 140, TFT_WHITE);
    }

    // 상단 진행 바
    int progW = (vfFrameCount > 1) ? ((vfCurFrame * 180) / (vfFrameCount - 1)) : 180;
    canvas.fillRoundRect(30, 214, 180, 5, 2, 0x1E293BU);
    canvas.fillRoundRect(30, 214, max(4, progW), 5, 2, 0xF472B6U);

    // 하단 3버튼 (배속 / 클립전환 / 영상업로드)
    const char* spdTxt[3] = { "0.7배속", "1.0배속", "1.5배속" };
    char slotTxt[16];
    snprintf(slotTxt, sizeof(slotTxt), "영상 #%d", vfCurSlot + 1);

    canvas.fillRoundRect(16,  228, 66, 32, 10, 0x1E293BU);
    canvas.fillRoundRect(87,  228, 66, 32, 10, 0x0284C7U);
    canvas.fillRoundRect(158, 228, 66, 32, 10, 0xDB2777U);

    canvas.setFont(&lgfx::fonts::efontKR_12);
    canvas.setTextDatum(MC_DATUM);
    canvas.setTextColor(TFT_WHITE);
    canvas.drawString(spdTxt[vfSpeedIdx], 49, 244);
    canvas.drawString(slotTxt, 120, 244);
    canvas.drawString("올리기", 191, 244);
  }
}
```
