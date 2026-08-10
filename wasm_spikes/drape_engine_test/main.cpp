// Spike for issue #25: does a real df::DrapeEngine, constructed via the real map::Framework and
// driven entirely by the new DrapeEngine::RenderWebFrame() once per paintGL() tick instead of
// FrontendRenderer/BackendRenderer's own background threads, render real map-shape geometry
// through the real message-handling code paths?
//
// Reuses the #18/#24 spikes' proven QOpenGLWindow + single non-shared GL context approach, but
// this time hosts the *real* engine (map::Framework -> df::DrapeEngine) instead of a hand-rolled
// GLFunctions/OGLContext smoke test. The one new piece is WebSingleContextFactory below: a
// dp::GraphicsContextFactory whose GetDrawContext()/GetResourcesUploadContext() both return the
// same context, since FrontendRenderer and BackendRenderer now run on the same thread and can't
// use WebGL's (unsupported) cross-thread context sharing to get two.
#include <QtGui/QGuiApplication>
#include <QtOpenGL/QOpenGLWindow>
#include <QtGui/QSurfaceFormat>
#include <QtCore/QTimer>

#include "map/framework.hpp"

#include "drape_frontend/drape_engine.hpp"

#include "drape/drape_global.hpp"
#include "drape/gl_functions.hpp"
#include "drape/gl_includes.hpp"
#include "drape/graphics_context_factory.hpp"
#include "drape/oglcontext.hpp"
#include "drape/support_manager.hpp"

#include "geometry/mercator.hpp"

#include <cstdio>
#include <memory>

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

// One dp::OGLContext, handed out for both drape_frontend/base_renderer.hpp's draw and
// resource-upload roles -- see base_renderer.cpp's CheckRenderingEnabled(), which is the only
// place that still distinguishes them (via ThreadName, not via which factory method was called).
// WaitForInitialization()/SetPresentAvailable() keep the base class's no-op defaults: those exist
// to rendezvous two independent renderer threads (see QtOGLContextFactory), which this
// single-thread driver has no need for.
class WebSingleContextFactory : public dp::GraphicsContextFactory
{
public:
  explicit WebSingleContextFactory(std::unique_ptr<dp::OGLContext> context) : m_context(std::move(context)) {}

  dp::GraphicsContext * GetDrawContext() override { return m_context.get(); }
  dp::GraphicsContext * GetResourcesUploadContext() override { return m_context.get(); }
  bool IsDrawContextCreated() const override { return m_context != nullptr; }
  bool IsUploadContextCreated() const override { return m_context != nullptr; }

private:
  std::unique_ptr<dp::OGLContext> m_context;
};
}  // namespace

class SpikeWindow : public QOpenGLWindow
{
protected:
  void initializeGL() override
  {
    printf("initializeGL() called\n");
    fflush(stdout);

    auto ctx = std::make_unique<CurrentOGLContext>();
    ctx->Init(dp::ApiVersion::OpenGLES3);
    m_contextFactory = std::make_unique<WebSingleContextFactory>(std::move(ctx));
    printf("WebSingleContextFactory ready\n");
    fflush(stdout);

    // Real Framework: loads the classificator/drules and registers World.mwm/WorldCoasts.mwm
    // (bundled into the wasm VFS per issue #13) exactly like the qt/ desktop app does.
    m_framework = std::make_unique<Framework>();
    printf("Framework constructed (classificator + maps loaded)\n");
    fflush(stdout);

    Framework::DrapeCreationParams params;
    params.m_apiVersion = dp::ApiVersion::OpenGLES3;
    params.m_surfaceWidth = width();
    params.m_surfaceHeight = height();
    params.m_visualScale = 1.0;

    m_framework->CreateDrapeEngine(make_ref(m_contextFactory.get()), std::move(params));
    m_framework->SetRenderingEnabled(nullptr);
    printf("DrapeEngine created\n");
    fflush(stdout);

    m_framework->OnSize(width(), height());
    // World.mwm/WorldCoasts.mwm only cover low-zoom world geometry (coastlines, borders) --
    // frame the whole world so real tiles actually get requested and rendered.
    m_framework->ShowRect(mercator::Bounds::FullRect(), false /* animation */);

    // In production this window would be driven entirely by paintGL(), which Qt schedules via
    // requestAnimationFrame -- proven to work in the #18 spike (a real, visible browser tab). But
    // this specific sandboxed browser-automation environment keeps the tab's
    // document.visibilityState permanently "hidden" regardless of focus, which fully suspends
    // rAF (confirmed independently while debugging #24) -- so paintGL() may never fire here at
    // all. Drive RenderWebFrame() from a repeating QTimer instead (Qt-for-WebAssembly's QTimer
    // runs on JS setTimeout, which is throttled but not suspended for hidden tabs) purely so this
    // spike's correctness can be verified in this environment; paintGL() below is left as the
    // real production driving path.
    auto * timer = new QTimer(this);
    connect(timer, &QTimer::timeout, this, &SpikeWindow::DriveOneFrame);
    timer->start(100);
  }

  void resizeGL(int w, int h) override
  {
    // Propagate browser-window resizes into the engine, mirroring what qt/'s MapWidget does on
    // native -- also a first exercise of the resize path under the merged web driver.
    if (m_framework && m_framework->IsDrapeEngineCreated())
      m_framework->OnSize(w, h);
  }

  void paintGL() override
  {
    if (!m_paintGLCalled)
    {
      printf("paintGL() called (Qt's normal paint scheduling is reaching this window)\n");
      fflush(stdout);
      m_paintGLCalled = true;
    }
    m_inPaintGL = true;
    DriveOneFrame();
    m_inPaintGL = false;
    // Self-schedule the next paint -- without this, a visible tab paints exactly once (initial
    // expose, before any geometry exists) and then shows that stale frame forever while the
    // QTimer advances the engine invisibly off-screen.
    update();
  }

private:
  void DriveOneFrame()
  {
    if (!m_framework || !m_framework->IsDrapeEngineCreated())
      return;

    if (!m_loggedFirstFrame)
    {
      printf("driving DrapeEngine::RenderWebFrame() for the first time\n");
      fflush(stdout);
    }

    // Qt only makes this window's GL context current automatically around paintGL() -- the
    // QTimer path calls this outside of that, so it must manage currency explicitly. Inside
    // paintGL() leave Qt's state alone: calling doneCurrent() there would release the context
    // before Qt's own post-paintGL buffer swap.
    if (!m_inPaintGL)
      makeCurrent();
    m_framework->GetDrapeEngine()->RenderWebFrame();
    if (!m_inPaintGL)
      doneCurrent();

    if (!m_loggedFirstFrame)
    {
      printf("first RenderWebFrame() completed without crashing\n");
      fflush(stdout);
      m_loggedFirstFrame = true;
    }

    ++m_frameCount;
    if (m_frameCount == 20)
    {
      printf("20 RenderWebFrame() calls completed without crashing\n");
      fflush(stdout);
    }

    // Issue #27: exercise the disable/re-enable path this spike didn't originally cover.
    // SetRenderingDisabled()/SetRenderingEnabled() now transition synchronously instead of the
    // blocking cross-thread handshake this would otherwise deadlock or crash on -- prove it by
    // actually calling them, not just reasoning about the code.
    if (m_frameCount == 30)
    {
      printf("calling SetRenderingDisabled(false)\n");
      fflush(stdout);
      m_framework->SetRenderingDisabled(false /* destroySurface */);
      printf("SetRenderingDisabled(false) returned without crashing or hanging\n");
      fflush(stdout);
    }
    else if (m_frameCount == 35)
    {
      // Frames 31-34 should have been silent no-ops (RenderWebFrame() skips ticking while
      // disabled) -- if we get here at all, that held (this call itself would never have run
      // otherwise, since it's driven by the very same DriveOneFrame() timer callback).
      printf("5 ticks passed while disabled with no crash/hang; calling SetRenderingEnabled(nullptr)\n");
      fflush(stdout);
      m_framework->SetRenderingEnabled(nullptr);
      printf("SetRenderingEnabled(nullptr) returned without crashing or hanging\n");
      fflush(stdout);
    }
    else if (m_frameCount == 45)
    {
      printf("10 more ticks completed after re-enabling; disable/re-enable cycle verified\n");
      fflush(stdout);
    }
  }

  std::unique_ptr<WebSingleContextFactory> m_contextFactory;
  std::unique_ptr<Framework> m_framework;
  bool m_loggedFirstFrame = false;
  bool m_paintGLCalled = false;
  bool m_inPaintGL = false;
  int m_frameCount = 0;
};

int main(int argc, char ** argv)
{
  QGuiApplication app(argc, argv);

  QSurfaceFormat fmt;
  fmt.setRenderableType(QSurfaceFormat::OpenGLES);
  fmt.setVersion(3, 0);
  fmt.setProfile(QSurfaceFormat::NoProfile);
  fmt.setDepthBufferSize(16);
  QSurfaceFormat::setDefaultFormat(fmt);

  SpikeWindow window;
  // Fill the container element (the harness page sizes it to the whole viewport).
  window.showMaximized();

  return app.exec();
}
