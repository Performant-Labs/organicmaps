#pragma once

#include "drape_frontend/message_acceptor.hpp"
#include "drape_frontend/threads_commutator.hpp"
#include "drape_frontend/tile_utils.hpp"

#include "drape/graphics_context_factory.hpp"
#include "drape/texture_manager.hpp"

#include "base/thread.hpp"

#include "std/target_os.hpp"

#include <atomic>
#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>

namespace df
{
using OnGraphicsContextInitialized = std::function<void()>;

class BaseRenderer : public MessageAcceptor
{
public:
  struct Params
  {
    Params(dp::ApiVersion apiVersion, ref_ptr<ThreadsCommutator> commutator,
           ref_ptr<dp::GraphicsContextFactory> factory, ref_ptr<dp::TextureManager> texMng,
           OnGraphicsContextInitialized const & onGraphicsContextInitialized)
      : m_apiVersion(apiVersion)
      , m_commutator(commutator)
      , m_oglContextFactory(factory)
      , m_texMng(texMng)
      , m_onGraphicsContextInitialized(onGraphicsContextInitialized)
    {}

    dp::ApiVersion m_apiVersion;
    ref_ptr<ThreadsCommutator> m_commutator;
    ref_ptr<dp::GraphicsContextFactory> m_oglContextFactory;
    ref_ptr<dp::TextureManager> m_texMng;
    OnGraphicsContextInitialized m_onGraphicsContextInitialized;
  };

  BaseRenderer(ThreadsCommutator::ThreadName name, Params const & params);

  bool CanReceiveMessages();

  void IterateRenderLoop();

  void SetRenderingEnabled(ref_ptr<dp::GraphicsContextFactory> contextFactory);
  void SetRenderingDisabled(bool const destroySurface);

  bool IsRenderingEnabled() const;

  dp::ApiVersion GetApiVersion() const { return m_apiVersion; }

#if defined(OMIM_OS_WEB)
  // PLATFORM_WEB's merged single-thread driver (df::DrapeEngine::RenderWebFrame) does not spawn
  // a background thread per renderer, so it must trigger each renderer's one-time context
  // creation and drain pending messages itself instead of that happening inside Routine::Do()
  // on a real OS thread.
  void CreateContextForWebDriver() { CreateContext(); }
  bool ProcessSingleMessageForWebDriver() { return ProcessSingleMessage(false /* waitForMessage */); }

  // PLATFORM_WEB only (issue #27): SetRenderingEnabled(bool)/CheckRenderingEnabled() below
  // implement a blocking cross-thread handshake -- the calling (UI) thread blocks until this
  // renderer's own thread notices and acknowledges via a mutex/condvar. On every other platform
  // that's safe, since those really are two different OS threads. Under the merged web driver
  // they're the same thread, so blocking here would deadlock exactly like issue #26's Blocker
  // sites and the RenderFrame() idle-wait already fixed for #25 -- and CheckRenderingEnabled()
  // would additionally crash outright (m_selfThread was never started, see the StartThread()
  // guards in FrontendRenderer/BackendRenderer's constructors, so its IRoutine is null).
  // Perform the same state transition synchronously and immediately instead: there's no other
  // thread to notify-and-wait-for when the caller already *is* the render thread.
  void SetRenderingEnabledForWebDriver(bool isEnabled);
#endif

protected:
#if defined(OMIM_OS_WEB)
  // Backs CanReceiveMessages() on web, where m_selfThread has no routine to probe. True from
  // construction; the Frontend/BackendRenderer FinalizeForWebDriver() overloads clear it so
  // late messages during DrapeEngine teardown are dropped, matching native's post-StopThread
  // behavior.
  bool m_webAcceptingMessages = true;
#endif
  dp::ApiVersion m_apiVersion;
  ref_ptr<ThreadsCommutator> m_commutator;
  ref_ptr<dp::GraphicsContextFactory> m_contextFactory;
  ref_ptr<dp::GraphicsContext> m_context;
  ref_ptr<dp::TextureManager> m_texMng;

  void StartThread();
  void StopThread();

  void CreateContext();

  void CheckRenderingEnabled();

  virtual std::unique_ptr<threads::IRoutine> CreateRoutine() = 0;

  virtual void RenderFrame() = 0;

  virtual void OnContextCreate() = 0;
  virtual void OnContextDestroy() = 0;

  virtual void OnRenderingEnabled() {}
  virtual void OnRenderingDisabled() {}

private:
  using TCompletionHandler = std::function<void()>;

  void IterateRenderLoopImpl();

  threads::Thread m_selfThread;
  ThreadsCommutator::ThreadName m_threadName;

  std::mutex m_renderingEnablingMutex;
  std::condition_variable m_renderingEnablingCondition;
  std::atomic<bool> m_isEnabled;
  TCompletionHandler m_renderingEnablingCompletionHandler;
  std::mutex m_completionHandlerMutex;
  bool m_wasNotified;
  std::atomic<bool> m_wasContextReset;

  OnGraphicsContextInitialized m_onGraphicsContextInitialized;
  static std::atomic<uint8_t> m_contextCounter;

  bool FilterContextDependentMessage(ref_ptr<Message> msg);
  void SetRenderingEnabled(bool const isEnabled);
  void Notify();
  void WakeUp();
};
}  // namespace df
