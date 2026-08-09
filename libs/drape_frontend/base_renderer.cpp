#include "drape_frontend/base_renderer.hpp"
#include "drape_frontend/message_subclasses.hpp"

#include <utility>

#if defined(OMIM_METAL_AVAILABLE)
namespace dp
{
extern void RenderFrameMediator(std::function<void()> && renderFrameFunction);
}  // namespace dp
#define RENDER_FRAME_MEDIATOR(renderFunction) dp::RenderFrameMediator([this] { renderFunction; })
#else
#define RENDER_FRAME_MEDIATOR(renderFunction) renderFunction
#endif

namespace df
{
// static
std::atomic<uint8_t> BaseRenderer::m_contextCounter(0);

BaseRenderer::BaseRenderer(ThreadsCommutator::ThreadName name, Params const & params)
  : m_apiVersion(params.m_apiVersion)
  , m_commutator(params.m_commutator)
  , m_contextFactory(params.m_oglContextFactory)
  , m_texMng(params.m_texMng)
  , m_threadName(name)
  , m_isEnabled(true)
  , m_renderingEnablingCompletionHandler(nullptr)
  , m_wasNotified(false)
  , m_wasContextReset(false)
  , m_onGraphicsContextInitialized(params.m_onGraphicsContextInitialized)
{
  m_commutator->RegisterThread(m_threadName, this);
}

void BaseRenderer::StartThread()
{
  m_selfThread.Create(CreateRoutine());
}

void BaseRenderer::StopThread()
{
  // stop rendering and close queue
  m_selfThread.GetRoutine()->Cancel();
  CloseQueue();

  // wake up render thread if necessary
  if (!m_isEnabled)
    WakeUp();

  // wait for render thread completion
  m_selfThread.Join();
}

void BaseRenderer::IterateRenderLoop()
{
  RENDER_FRAME_MEDIATOR(IterateRenderLoopImpl());
}

void BaseRenderer::IterateRenderLoopImpl()
{
  RenderFrame();
  CheckRenderingEnabled();
}

void BaseRenderer::SetRenderingEnabled(ref_ptr<dp::GraphicsContextFactory> contextFactory)
{
  if (m_wasContextReset && contextFactory != nullptr)
    m_contextFactory = contextFactory;
#if defined(OMIM_OS_WEB)
  SetRenderingEnabledForWebDriver(true);
#else
  SetRenderingEnabled(true);
#endif
}

void BaseRenderer::SetRenderingDisabled(bool const destroySurface)
{
  if (destroySurface)
    m_wasContextReset = true;
#if defined(OMIM_OS_WEB)
  SetRenderingEnabledForWebDriver(false);
#else
  SetRenderingEnabled(false);
#endif
}

bool BaseRenderer::IsRenderingEnabled() const
{
  return m_isEnabled;
}

void BaseRenderer::SetRenderingEnabled(bool const isEnabled)
{
  if (isEnabled == m_isEnabled)
    return;

  // here we have to wait for completion of internal SetRenderingEnabled
  std::mutex completionMutex;
  std::condition_variable completionCondition;
  bool notified = false;
  auto handler = [&]()
  {
    std::lock_guard<std::mutex> lock(completionMutex);
    notified = true;
    completionCondition.notify_one();
  };

  {
    std::lock_guard<std::mutex> lock(m_completionHandlerMutex);
    m_renderingEnablingCompletionHandler = std::move(handler);
  }

  if (isEnabled)
  {
    // wake up rendering thread
    WakeUp();
  }
  else
  {
    // here we set up value only if rendering disabled
    m_isEnabled = false;

    // if renderer thread is waiting for message let it go
    CancelMessageWaiting();
  }

  std::unique_lock<std::mutex> lock(completionMutex);
  completionCondition.wait(lock, [&notified] { return notified; });
}

bool BaseRenderer::FilterContextDependentMessage(ref_ptr<Message> msg)
{
  return msg->IsGraphicsContextDependent();
}

void BaseRenderer::CreateContext()
{
  OnContextCreate();

  m_contextCounter++;
  uint8_t constexpr kContextCount = 2;
  if (m_contextCounter == kContextCount && m_onGraphicsContextInitialized)
    m_onGraphicsContextInitialized();
}

void BaseRenderer::CheckRenderingEnabled()
{
#if defined(OMIM_OS_WEB)
  // No-op: PLATFORM_WEB's merged driver handles the enable/disable transition synchronously in
  // SetRenderingEnabledForWebDriver() at the moment it's requested, instead of leaving this
  // renderer's own per-tick loop to notice and react to it -- see that method's declaration in
  // base_renderer.hpp for why. df::DrapeEngine::RenderWebFrame() checks IsRenderingEnabled()
  // itself before ticking at all while disabled.
#else
  if (!m_isEnabled)
  {
    dp::GraphicsContext * context = nullptr;

    if (m_wasContextReset)
    {
      using namespace std::placeholders;
      EnableMessageFiltering(std::bind(&BaseRenderer::FilterContextDependentMessage, this, _1));
      OnContextDestroy();
      CHECK(m_contextCounter > 0, ());
      m_contextCounter--;
    }
    else
    {
      bool const isDrawContext = m_threadName == ThreadsCommutator::RenderThread;
      context = isDrawContext ? m_contextFactory->GetDrawContext() : m_contextFactory->GetResourcesUploadContext();
      context->SetRenderingEnabled(false);
    }

    OnRenderingDisabled();

    // notify initiator-thread about rendering disabling
    Notify();

    // wait for signal
    std::unique_lock<std::mutex> lock(m_renderingEnablingMutex);
    m_renderingEnablingCondition.wait(lock, [this] { return m_wasNotified; });

    m_wasNotified = false;

    bool needCreateContext = false;
    if (!m_selfThread.GetRoutine()->IsCancelled())
    {
      // here rendering is enabled again
      m_isEnabled = true;

      if (m_wasContextReset)
      {
        m_wasContextReset = false;
        needCreateContext = true;
      }
      else
      {
        context->SetRenderingEnabled(true);
      }
    }

    if (needCreateContext)
      DisableMessageFiltering();

    // notify initiator-thread about rendering enabling
    // m_renderingEnablingCompletionHandler will be setup before awakening of this thread
    Notify();

    OnRenderingEnabled();

    if (needCreateContext)
      CreateContext();
  }
#endif
}

#if defined(OMIM_OS_WEB)
void BaseRenderer::SetRenderingEnabledForWebDriver(bool isEnabled)
{
  if (isEnabled == m_isEnabled)
    return;

  if (!isEnabled)
  {
    // Mirrors CheckRenderingEnabled()'s disable branch above, minus the notify-and-wait: nothing
    // else needs telling, since this thread is the one doing the disabling.
    m_isEnabled = false;

    if (m_wasContextReset)
    {
      using namespace std::placeholders;
      EnableMessageFiltering(std::bind(&BaseRenderer::FilterContextDependentMessage, this, _1));
      OnContextDestroy();
      CHECK(m_contextCounter > 0, ());
      m_contextCounter--;
    }
    else
    {
      bool const isDrawContext = m_threadName == ThreadsCommutator::RenderThread;
      dp::GraphicsContext * context =
          isDrawContext ? m_contextFactory->GetDrawContext() : m_contextFactory->GetResourcesUploadContext();
      context->SetRenderingEnabled(false);
    }

    OnRenderingDisabled();
  }
  else
  {
    // Mirrors CheckRenderingEnabled()'s re-enable branch above.
    m_isEnabled = true;

    bool needCreateContext = false;
    if (m_wasContextReset)
    {
      m_wasContextReset = false;
      needCreateContext = true;
    }
    else
    {
      bool const isDrawContext = m_threadName == ThreadsCommutator::RenderThread;
      dp::GraphicsContext * context =
          isDrawContext ? m_contextFactory->GetDrawContext() : m_contextFactory->GetResourcesUploadContext();
      context->SetRenderingEnabled(true);
    }

    if (needCreateContext)
      DisableMessageFiltering();

    OnRenderingEnabled();

    if (needCreateContext)
      CreateContext();
  }
}
#endif

void BaseRenderer::Notify()
{
  std::function<void()> handler;
  {
    std::lock_guard<std::mutex> lock(m_completionHandlerMutex);
    handler = std::move(m_renderingEnablingCompletionHandler);
    m_renderingEnablingCompletionHandler = nullptr;
  }

  if (handler != nullptr)
    handler();
}

void BaseRenderer::WakeUp()
{
  std::lock_guard<std::mutex> lock(m_renderingEnablingMutex);
  m_wasNotified = true;
  m_renderingEnablingCondition.notify_one();
}

bool BaseRenderer::CanReceiveMessages()
{
#if defined(OMIM_OS_WEB)
  // m_selfThread never gets a routine on web (StartThread() is skipped -- the merged driver in
  // df::DrapeEngine::RenderWebFrame() drains the queues instead), so the native liveness probe
  // below would always say false and ThreadsCommutator::PostMessage() would silently discard
  // every message to this renderer. Report liveness from an explicit flag instead, cleared when
  // the web driver finalizes this renderer at shutdown.
  return m_webAcceptingMessages;
#else
  threads::IRoutine * routine = m_selfThread.GetRoutine();
  return routine != nullptr && !routine->IsCancelled();
#endif
}
}  // namespace df
