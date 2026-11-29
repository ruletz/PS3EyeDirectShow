// TestClient.cpp - Reader built on the real shared-memory client.
// Usage: TestClient.exe <client_id> <duration_seconds>
//
// Run several at once to check multi-app sharing: every client should report
// close to the camera's frame rate, because each one tracks its own frame
// marker instead of competing for the shared frame event.

#include "PS3EyeSharedMemory.h"
#include <cstdio>
#include <cstdlib>
#include <vector>

int main(int argc, char **argv) {
  const char *clientId = argc > 1 ? argv[1] : "client";
  const int durationSecs = argc > 2 ? atoi(argv[2]) : 10;

  PS3EyeSharedMemoryClient client;
  if (!client.Connect()) {
    printf("CLIENT %s: cannot connect (is PS3EyeCaptureService running?)\n",
           clientId);
    return 1;
  }

  std::vector<uint8_t> frame(PS3EYE_FRAME_SIZE);
  UINT32 width = 0, height = 0, format = 0;
  client.GetFrameInfo(&width, &height, &format, nullptr);
  printf("CLIENT %s: connected, %ux%u\n", clientId, width, height);

  int framesRead = 0;
  UINT64 lastFrame = 0, timestamp = 0;
  const ULONGLONG start = GetTickCount64();
  const ULONGLONG end = start + durationSecs * 1000ULL;

  while (GetTickCount64() < end) {
    if (!client.WaitForFrame(100))
      continue;
    if (client.ReadFrame(frame.data(), PS3EYE_FRAME_SIZE, &lastFrame,
                         &timestamp))
      framesRead++;
  }

  const ULONGLONG elapsed = GetTickCount64() - start;
  printf("CLIENT %s: %d frames in %.1fs (%.1f fps), last frame %llu\n", clientId,
         framesRead, elapsed / 1000.0,
         framesRead * 1000.0 / (double)elapsed,
         (unsigned long long)lastFrame);
  return framesRead > 0 ? 0 : 1;
}
