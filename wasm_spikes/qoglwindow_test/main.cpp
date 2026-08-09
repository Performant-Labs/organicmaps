// Spike for issue #24: does synchronous draining of a realistic upload burst inside a single
// paintGL() call visibly stall the browser's main thread under Qt-for-WebAssembly?
//
// Extends the #18 spike (real on-screen QOpenGLWindow, single non-shared GL context, drape's
// GLFunctions/OGLContext wrapper -- already proven to work) with a burst simulation: after a
// few seconds of steady-state rendering, one paintGL() call synchronously creates+uploads N
// small GL buffers, matching #21's finding that a real tile-loading burst (pan/zoom) produces
// dozens-to-hundreds of small per-feature messages, each doing one small vertex-buffer upload.
//
// Two independent timing signals are logged to the console:
//   1. C++-side wall-clock time for the burst upload loop itself (std::chrono).
//   2. JS-side requestAnimationFrame delta logging, running independently of Qt's own paint
//      scheduling, so a stall shows up as a frame-to-frame gap even if Qt's internal scheduling
//      tries to mask it.
#include <QtGui/QGuiApplication>
#include <QtOpenGL/QOpenGLWindow>
#include <QtGui/QSurfaceFormat>
#include <QtCore/QTimer>

#include "drape/color.hpp"
#include "drape/drape_global.hpp"
#include "drape/gl_functions.hpp"
#include "drape/gl_includes.hpp"
#include "drape/oglcontext.hpp"
#include "drape/support_manager.hpp"

#include <chrono>
#include <cstdio>
#include <memory>
#include <vector>

#ifdef __EMSCRIPTEN__
#include <emscripten/emscripten.h>
#endif

namespace
{
class CurrentOGLContext : public dp::OGLContext
{
public:
  void MakeCurrent() override {}
  void DoneCurrent() override {}
  void Present() override { GLFunctions::glFinish(); }
  void SetFramebuffer(ref_ptr<dp::BaseFramebuffer>) override {}
  void ForgetFramebuffer(ref_ptr<dp::BaseFramebuffer>) override {}
  void ApplyFramebuffer(std::string const &) override {}
};

// Matches #21's finding: a real tile-loading burst produces dozens-to-hundreds of small
// per-feature messages. Test a range from realistic to deliberately-excessive, to find
// actual headroom rather than just a single pass/fail data point.
int constexpr kBurstSizes[] = {100, 300, 1000, 3000, 10000};
// A few KB per small vertex/index buffer -- realistic for one map-feature shape's geometry.
int constexpr kBufferBytes = 2048;
}  // namespace

#ifdef __EMSCRIPTEN__
EM_JS(void, StartRafDeltaLogger, (), {
  console.log('[diag] document.visibilityState=' + document.visibilityState + ' hasFocus=' + document.hasFocus());
  document.addEventListener('visibilitychange', function() {
    console.log('[diag] visibilitychange -> ' + document.visibilityState);
  });
  var last = performance.now();
  var start = last;
  var frameCount = 0;
  function tick() {
    var now = performance.now();
    var delta = now - last;
    last = now;
    frameCount++;
    // Log every frame for the first 8 seconds unconditionally, so we can see the real
    // frame-to-frame cadence rather than only catching post-hoc big spikes.
    if (now - start < 8000) {
      console.log('[raf-delta] frame ' + frameCount + ': ' + delta.toFixed(1) + 'ms since previous, t=' + (now - start).toFixed(0) + 'ms');
    } else if (delta > 30) {
      console.log('[raf-delta] ' + delta.toFixed(1) + 'ms since previous frame (frame ' + frameCount + ')');
    }
    requestAnimationFrame(tick);
  }
  requestAnimationFrame(tick);
});
#endif

class SpikeWindow : public QOpenGLWindow
{
protected:
  void initializeGL() override
  {
    printf("initializeGL() called\n");
    fflush(stdout);
    auto ctx = std::make_unique<CurrentOGLContext>();
    ctx->Init(dp::ApiVersion::OpenGLES3);
    dp::SupportManager::Instance().Init(make_ref(ctx));
    m_context = std::move(ctx);
    printf("drape context Init() completed without crashing\n");
    fflush(stdout);

    // Don't rely on paintGL()/update() to trigger the burst: this spike runs inside a headless
    // browser-automation sandbox where the tab's document.visibilityState is permanently
    // "hidden" regardless of focus (confirmed via the diagnostic below), and Chrome fully
    // suspends requestAnimationFrame for hidden tabs -- so paintGL() never gets scheduled here
    // at all. Qt-for-WebAssembly's QTimer runs on JS setTimeout, which is merely throttled (not
    // suspended) in hidden tabs, so drive the burst from a QTimer instead, making the GL context
    // current explicitly since we're outside paintGL().
    QTimer::singleShot(500, this, &SpikeWindow::RunBurst);
  }

  void paintGL() override
  {
    if (!m_context)
      return;
    m_context->SetViewport(0, 0, width(), height());
    m_context->SetClearColor(m_triggered ? dp::Color(20, 140, 20, 255)  // green after the burst
                                          : dp::Color(220, 20, 60, 255));  // crimson before
    m_context->Clear(dp::ClearBits::ColorBit | dp::ClearBits::DepthBit, 0);
    m_context->Flush();
  }

private:
  void RunBurst()
  {
    printf("[burst] timer fired, starting burst sweep\n");
    fflush(stdout);
    makeCurrent();
    std::vector<uint8_t> const payload(kBufferBytes, 0x42);
    for (int const count : kBurstSizes)
    {
      auto const start = std::chrono::high_resolution_clock::now();

      std::vector<uint32_t> buffers(count);
      glGenBuffers(count, buffers.data());
      for (int i = 0; i < count; ++i)
      {
        // Mirrors what a real MapShapeReaded/FlushTile handler does per shape: bind + upload a
        // small vertex buffer. Not going through drape's Batcher/TextureManager here -- this
        // spike is purely about GL call volume + timing, not drape's higher-level pipeline.
        glBindBuffer(GL_ARRAY_BUFFER, buffers[i]);
        glBufferData(GL_ARRAY_BUFFER, payload.size(), payload.data(), GL_STATIC_DRAW);
      }
      glDeleteBuffers(count, buffers.data());

      auto const end = std::chrono::high_resolution_clock::now();
      double const ms = std::chrono::duration<double, std::milli>(end - start).count();
      printf("[burst] drained %d messages (%d bytes each) synchronously in %.2fms (%.4fms/message)\n", count,
             kBufferBytes, ms, ms / count);
      fflush(stdout);
    }
    doneCurrent();
    m_triggered = true;
    printf("[burst] sweep complete\n");
    fflush(stdout);
  }

  std::unique_ptr<dp::GraphicsContext> m_context;
  bool m_triggered = false;
};

int main(int argc, char ** argv)
{
  QGuiApplication app(argc, argv);

#ifdef __EMSCRIPTEN__
  StartRafDeltaLogger();
#endif

  QSurfaceFormat fmt;
  fmt.setRenderableType(QSurfaceFormat::OpenGLES);
  fmt.setVersion(3, 0);
  fmt.setProfile(QSurfaceFormat::NoProfile);
  fmt.setDepthBufferSize(16);
  QSurfaceFormat::setDefaultFormat(fmt);

  SpikeWindow window;
  window.resize(400, 300);
  window.show();

  return app.exec();
}
