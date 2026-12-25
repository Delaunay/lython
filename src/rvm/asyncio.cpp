//
// asyncio: the python code of the module, compiled when it is first imported (like abc)
//
// The coroutines are driven by tasks (Task._step sends to the coroutine, a Future it awaits
// wakes the task up) scheduled by an event loop whose timers are the ones of the loop of the VM
// (the _loop module, src/rvm/loop.h: libuv or the portable backend): asyncio.sleep(t) is a timer
// of the loop. The tasks awaiting a threads.Channel / threads.Thread (recv_async, send_async,
// join_async, to_thread) wait for a future the channel / thread wakes up by posting its id to the
// inbox of the loop (LoopInbox), from any thread (_wait_native, _channel_recv...).
//

#include "rvm/compiler.h"
#include "rvm/object.h"
#include "rvm/vm.h"

namespace lython {
namespace rvm {

static const char* const asyncio_source = R"PY("""asyncio: coroutines driven by the event loop of the VM (the _loop module)."""

import _loop
import sys as _sys

__all__ = [
    "run", "sleep", "gather", "create_task", "ensure_future", "wait_for", "shield",
    "wait", "as_completed", "timeout", "timeout_at", "Timeout", "to_thread",
    "FIRST_COMPLETED", "FIRST_EXCEPTION", "ALL_COMPLETED",
    "get_event_loop", "get_running_loop", "new_event_loop", "set_event_loop",
    "current_task", "all_tasks", "iscoroutine", "iscoroutinefunction", "isfuture",
    "Future", "Task", "TaskGroup", "Event", "Lock", "Semaphore", "BoundedSemaphore",
    "Queue", "QueueEmpty", "QueueFull", "CancelledError", "InvalidStateError",
    "TimeoutError", "AbstractEventLoop", "Handle", "TimerHandle",
    "open_connection", "start_server", "StreamReader", "StreamWriter", "Server",
    "IncompleteReadError", "LimitOverrunError",
]

TimeoutError = TimeoutError


class CancelledError(BaseException):
    """The Future or Task was cancelled."""


class InvalidStateError(Exception):
    """The operation is not allowed in this state."""


class QueueEmpty(Exception):
    """Raised when Queue.get_nowait() is called on an empty Queue."""


class QueueFull(Exception):
    """Raised when the Queue.put_nowait() method is called on a full Queue."""


async def _coroutine_sample():
    pass


_sample = _coroutine_sample()
_CoroutineType = type(_sample)
_sample.close()
del _sample


def iscoroutine(obj):
    return type(obj) is _CoroutineType


def isfuture(obj):
    return getattr(obj, "_asyncio_future_blocking", None) is not None


_CO_COROUTINE = 0x80


def iscoroutinefunction(func):
    # a function defined with async def (through bound methods and functools.partial)
    while True:
        if hasattr(func, "__func__"):
            func = func.__func__
        elif type(func).__name__ == "partial" and hasattr(func, "func"):
            func = func.func
        else:
            break
    if getattr(func, "_is_coroutine", None) is _is_coroutine:
        return True
    code = getattr(func, "__code__", None)
    return code is not None and bool(code.co_flags & _CO_COROUTINE)


_is_coroutine = object()


_PENDING = "PENDING"
_CANCELLED = "CANCELLED"
_FINISHED = "FINISHED"


# Event loop
# ----------

def _format_callback(callback, args):
    name = getattr(callback, "__qualname__", None) or getattr(callback, "__name__", None)
    if name is None:
        name = repr(callback)
    return name + "(" + ", ".join(repr(arg) for arg in args) + ")"


class Handle:
    def __init__(self, callback, args, loop):
        self._callback = callback
        self._args = args
        self._loop = loop
        self._cancelled = False

    def __repr__(self):
        state = " cancelled" if self._cancelled else ""
        return f"<{type(self).__name__}{state} {_format_callback(self._callback, self._args)}>"

    def cancel(self):
        self._cancelled = True

    def cancelled(self):
        return self._cancelled

    def get_context(self):
        return None

    def _run(self):
        try:
            self._callback(*self._args)
        except (SystemExit, KeyboardInterrupt):
            raise
        except BaseException as exc:
            self._loop.call_exception_handler({
                "message": f"Exception in callback {_format_callback(self._callback, self._args)}",
                "exception": exc,
                "handle": self,
            })


class TimerHandle(Handle):
    def __init__(self, when, timer_id, callback, args, loop):
        super().__init__(callback, args, loop)
        self._when = when
        self._id = timer_id

    def when(self):
        return self._when

    def cancel(self):
        if not self._cancelled:
            self._cancelled = True
            self._loop._cancel_timer(self)


class AbstractEventLoop:
    pass


class _EventLoop(AbstractEventLoop):
    """The callbacks ready to run, and the timers of the loop of the VM."""

    def __init__(self):
        self._ready = []
        self._timers = {}
        self._watches = {}  # id -> the future a native object (threads) wakes up through _loop
        self._timer_id = 0
        self._stopping = False
        self._running = False
        self._closed = False
        self._tasks = []
        self._current_task = None
        self._exception_handler = None
        self._debug = False

    def __repr__(self):
        return (f"<{type(self).__name__} running={self._running} closed={self._closed} "
                f"debug={self._debug}>")

    def get_debug(self):
        return self._debug

    def set_debug(self, enabled):
        self._debug = bool(enabled)

    def time(self):
        return _loop.time()

    def call_soon(self, callback, *args, context=None):
        self._check_closed()
        handle = Handle(callback, args, self)
        self._ready.append(handle)
        return handle

    def call_later(self, delay, callback, *args, context=None):
        self._check_closed()
        self._timer_id += 1
        handle = TimerHandle(self.time() + delay, self._timer_id, callback, args, self)
        self._timers[self._timer_id] = handle
        _loop.timer_start(delay, self._timer_id)
        return handle

    def call_at(self, when, callback, *args, context=None):
        return self.call_later(when - self.time(), callback, *args)

    def _watch(self, future):
        # an id a native object posts to the inbox of _loop: it sets the future's result
        self._timer_id += 1
        self._watches[self._timer_id] = future
        return self._timer_id

    def _unwatch(self, watch_id):
        self._watches.pop(watch_id, None)

    def _cancel_timer(self, handle):
        if self._timers.pop(handle._id, None) is not None:
            _loop.timer_stop(handle._id)

    def create_future(self):
        return Future(loop=self)

    def create_task(self, coro, *, name=None, context=None):
        self._check_closed()
        return Task(coro, loop=self, name=name)

    def is_running(self):
        return self._running

    def run_in_executor(self, executor, func, *args):
        # the default executor is a VM thread per call (asyncio.to_thread)
        self._check_closed()
        if executor is not None:
            raise NotImplementedError("run_in_executor: only the default executor (None) is supported")
        return self.create_task(to_thread(func, *args))

    def get_exception_handler(self):
        return self._exception_handler

    def set_exception_handler(self, handler):
        if handler is not None and not callable(handler):
            raise TypeError(f"A callable object or None is expected, got {handler!r}")
        self._exception_handler = handler

    def default_exception_handler(self, context):
        message = context.get("message")
        if not message:
            message = "Unhandled exception in event loop"
        exception = context.get("exception")
        lines = [message]
        for key in sorted(context):
            if key in ("message", "exception"):
                continue
            lines.append(f"{key}: {context[key]!r}")
        text = "\n".join(lines)
        if exception is not None:
            text += "\n" + _loop.format_exception(exception).rstrip("\n")
        print(text, file=_sys.stderr)

    def call_exception_handler(self, context):
        if self._exception_handler is None:
            try:
                self.default_exception_handler(context)
            except (SystemExit, KeyboardInterrupt):
                raise
            except BaseException:
                pass
            return
        try:
            self._exception_handler(self, context)
        except (SystemExit, KeyboardInterrupt):
            raise
        except BaseException as exc:
            try:
                self.default_exception_handler({
                    "message": "Unhandled error in exception handler",
                    "exception": exc,
                    "context": context,
                })
            except (SystemExit, KeyboardInterrupt):
                raise
            except BaseException:
                pass

    def is_closed(self):
        return self._closed

    def _check_closed(self):
        if self._closed:
            raise RuntimeError("Event loop is closed")

    def stop(self):
        self._stopping = True

    def close(self):
        if self._running:
            raise RuntimeError("Cannot close a running event loop")
        for timer_id in list(self._timers):
            _loop.timer_stop(timer_id)
        self._timers.clear()
        self._watches.clear()
        self._ready.clear()
        self._closed = True

    def _run_once(self):
        # wait in the loop for the next timer or post when nothing is ready
        block = not self._ready and not self._stopping
        for timer_id in _loop.run(block):
            handle = self._timers.pop(timer_id, None)
            if handle is not None:
                if not handle._cancelled:
                    self._ready.append(handle)
                continue
            future = self._watches.pop(timer_id, None)
            if future is not None and not future.done():
                future.set_result(None)
        if block and not self._ready and not self._timers and not _loop.threads:
            raise RuntimeError("the event loop would wait forever: the tasks wait for channels "
                               "or threads, and this build has no threads")
        ready = self._ready
        self._ready = []
        for handle in ready:
            if not handle._cancelled:
                handle._run()

    def run_forever(self):
        global _running_loop
        self._check_closed()
        if self._running:
            raise RuntimeError("This event loop is already running")
        if _running_loop is not None:
            raise RuntimeError("Cannot run the event loop while another loop is running")
        self._running = True
        _running_loop = self
        try:
            while not self._stopping:
                if not self._ready and not self._timers and not self._watches:
                    # nothing can wake the loop up
                    break
                self._run_once()
        finally:
            self._stopping = False
            self._running = False
            _running_loop = None

    def run_until_complete(self, future):
        self._check_closed()
        future = ensure_future(future, loop=self)
        future.add_done_callback(_stop_loop)
        try:
            self.run_forever()
        finally:
            future.remove_done_callback(_stop_loop)
        if not future.done():
            raise RuntimeError("Event loop stopped before Future completed.")
        return future.result()


def _stop_loop(future):
    future._loop.stop()


_running_loop = None
_event_loop = None


def get_running_loop():
    if _running_loop is None:
        raise RuntimeError("no running event loop")
    return _running_loop


def _get_running_loop():
    return _running_loop


def new_event_loop():
    return _EventLoop()


def set_event_loop(loop):
    global _event_loop
    _event_loop = loop


def get_event_loop():
    global _event_loop
    if _running_loop is not None:
        return _running_loop
    if _event_loop is None:
        _event_loop = new_event_loop()
    return _event_loop


# Futures and tasks
# -----------------

class Future:
    _asyncio_future_blocking = False
    # an exception nobody retrieved is reported when the future is finalized
    _log_traceback = False

    def __init__(self, *, loop=None):
        self._loop = loop if loop is not None else get_event_loop()
        self._state = _PENDING
        self._result = None
        self._exception = None
        self._callbacks = []
        self._cancel_message = None

    def __repr__(self):
        name = type(self).__name__
        if self._state == _FINISHED:
            if self._exception is not None:
                return f"<{name} finished exception={self._exception!r}>"
            return f"<{name} finished result={self._result!r}>"
        return f"<{name} {self._state.lower()}>"

    def get_loop(self):
        return self._loop

    def _make_cancelled_error(self):
        if self._cancel_message is None:
            return CancelledError()
        return CancelledError(self._cancel_message)

    def cancel(self, msg=None):
        if self._state != _PENDING:
            return False
        self._state = _CANCELLED
        self._cancel_message = msg
        self._schedule_callbacks()
        return True

    def _schedule_callbacks(self):
        callbacks = self._callbacks
        self._callbacks = []
        for callback in callbacks:
            self._loop.call_soon(callback, self)

    def cancelled(self):
        return self._state == _CANCELLED

    def done(self):
        return self._state != _PENDING

    def result(self):
        if self._state == _CANCELLED:
            raise self._make_cancelled_error()
        if self._state != _FINISHED:
            raise InvalidStateError("Result is not ready.")
        self._log_traceback = False
        if self._exception is not None:
            raise self._exception
        return self._result

    def exception(self):
        if self._state == _CANCELLED:
            raise self._make_cancelled_error()
        if self._state != _FINISHED:
            raise InvalidStateError("Exception is not set.")
        self._log_traceback = False
        return self._exception

    def add_done_callback(self, fn, *, context=None):
        if self._state != _PENDING:
            self._loop.call_soon(fn, self)
        else:
            self._callbacks.append(fn)

    def remove_done_callback(self, fn):
        kept = [callback for callback in self._callbacks if callback != fn]
        removed = len(self._callbacks) - len(kept)
        self._callbacks = kept
        return removed

    def set_result(self, result):
        if self._state != _PENDING:
            raise InvalidStateError(f"{self._state}: {self!r}")
        self._result = result
        self._state = _FINISHED
        self._schedule_callbacks()

    def set_exception(self, exception):
        if self._state != _PENDING:
            raise InvalidStateError(f"{self._state}: {self!r}")
        if isinstance(exception, type):
            exception = exception()
        if isinstance(exception, StopIteration):
            raise TypeError("StopIteration interacts badly with generators and cannot be raised into a Future")
        self._exception = exception
        self._state = _FINISHED
        self._schedule_callbacks()
        self._log_traceback = True

    def __del__(self):
        if not self._log_traceback:
            return
        self._loop.call_exception_handler({
            "message": f"{self.__class__.__name__} exception was never retrieved",
            "exception": self._exception,
            "future": self,
        })

    def __await__(self):
        if not self.done():
            self._asyncio_future_blocking = True
            yield self
        if not self.done():
            raise RuntimeError("await wasn't used with future")
        return self.result()

    __iter__ = __await__


_task_count = 0


class Task(Future):
    """A coroutine scheduled on the event loop: each step runs it until its next await."""

    def __init__(self, coro, *, loop=None, name=None, context=None):
        global _task_count
        super().__init__(loop=loop)
        if not iscoroutine(coro):
            raise TypeError(f"a coroutine was expected, got {coro!r}")
        _task_count += 1
        self._name = name if name is not None else f"Task-{_task_count}"
        self._coro = coro
        self._fut_waiter = None
        self._must_cancel = False
        self._num_cancels_requested = 0
        self._loop.call_soon(self._step)
        self._loop._tasks.append(self)

    def __repr__(self):
        state = self._state.lower()
        if self._state == _FINISHED:
            if self._exception is not None:
                return f"<Task finished name={self._name!r} exception={self._exception!r}>"
            return f"<Task finished name={self._name!r} result={self._result!r}>"
        return f"<Task {state} name={self._name!r}>"

    def get_coro(self):
        return self._coro

    def get_name(self):
        return self._name

    def set_name(self, value):
        self._name = str(value)

    def cancel(self, msg=None):
        if self.done():
            return False
        self._num_cancels_requested += 1
        if self._fut_waiter is not None:
            if self._fut_waiter.cancel(msg=msg):
                # the task is woken up by the cancelled future, CancelledError is thrown in
                return True
        self._must_cancel = True
        self._cancel_message = msg
        return True

    def cancelling(self):
        return self._num_cancels_requested

    def uncancel(self):
        if self._num_cancels_requested > 0:
            self._num_cancels_requested -= 1
        return self._num_cancels_requested

    def _step(self, exc=None):
        if self.done():
            raise InvalidStateError(f"_step(): already done: {self!r}, {exc!r}")
        if self._must_cancel:
            if not isinstance(exc, CancelledError):
                exc = self._make_cancelled_error()
            self._must_cancel = False
        self._fut_waiter = None
        loop = self._loop
        previous = loop._current_task
        loop._current_task = self
        try:
            if exc is None:
                result = self._coro.send(None)
            else:
                result = self._coro.throw(exc)
        except StopIteration as stop:
            if self._must_cancel:
                self._must_cancel = False
                super().cancel(msg=self._cancel_message)
            else:
                super().set_result(stop.value)
        except CancelledError as cancelled:
            if cancelled.args:
                self._cancel_message = cancelled.args[0]
            super().cancel(msg=self._cancel_message)
        except (KeyboardInterrupt, SystemExit) as error:
            super().set_exception(error)
            raise
        except BaseException as error:
            super().set_exception(error)
        else:
            blocking = getattr(result, "_asyncio_future_blocking", None)
            if blocking is not None:
                if result._loop is not loop:
                    loop.call_soon(self._step, RuntimeError(
                        f"Task {self!r} got Future {result!r} attached to a different loop"))
                elif blocking:
                    if result is self:
                        loop.call_soon(self._step, RuntimeError(f"Task cannot await on itself: {self!r}"))
                    else:
                        result._asyncio_future_blocking = False
                        result.add_done_callback(self._wakeup)
                        self._fut_waiter = result
                        if self._must_cancel:
                            if self._fut_waiter.cancel(msg=self._cancel_message):
                                self._must_cancel = False
                else:
                    loop.call_soon(self._step, RuntimeError(
                        f"yield was used instead of yield from in task {self!r} with {result!r}"))
            elif result is None:
                # a bare yield (sleep(0)): run again on the next iteration of the loop
                loop.call_soon(self._step)
            else:
                loop.call_soon(self._step, RuntimeError(f"Task got bad yield: {result!r}"))
        finally:
            loop._current_task = previous
            if self.done() and self in loop._tasks:
                loop._tasks.remove(self)

    def _wakeup(self, future):
        try:
            future.result()
        except BaseException as exc:
            self._step(exc)
        else:
            self._step()


def current_task(loop=None):
    if loop is None:
        loop = get_running_loop()
    return loop._current_task


def all_tasks(loop=None):
    if loop is None:
        loop = get_running_loop()
    return {task for task in loop._tasks if not task.done()}


def create_task(coro, *, name=None, context=None):
    return get_running_loop().create_task(coro, name=name)


async def _wrap_awaitable(awaitable):
    return await awaitable


def ensure_future(coro_or_future, *, loop=None):
    if isfuture(coro_or_future):
        return coro_or_future
    if loop is None:
        loop = get_event_loop()
    if iscoroutine(coro_or_future):
        return loop.create_task(coro_or_future)
    if hasattr(coro_or_future, "__await__"):
        return loop.create_task(_wrap_awaitable(coro_or_future))
    raise TypeError("An asyncio.Future, a coroutine or an awaitable is required")


class _Sleep0:
    def __await__(self):
        yield


def _set_result_unless_cancelled(future, result):
    if not future.cancelled():
        future.set_result(result)


async def sleep(delay, result=None):
    if delay <= 0:
        await _Sleep0()
        return result
    loop = get_running_loop()
    future = loop.create_future()
    handle = loop.call_later(delay, _set_result_unless_cancelled, future, result)
    try:
        return await future
    finally:
        handle.cancel()


class _GatheringFuture(Future):
    def __init__(self, children, *, loop):
        super().__init__(loop=loop)
        self._children = children
        self._cancel_requested = False

    def cancel(self, msg=None):
        if self.done():
            return False
        cancelled = False
        for child in self._children:
            if child.cancel(msg=msg):
                cancelled = True
        if cancelled:
            self._cancel_requested = True
        return cancelled


def gather(*coros_or_futures, return_exceptions=False):
    loop = _running_loop if _running_loop is not None else get_event_loop()
    if not coros_or_futures:
        outer = loop.create_future()
        outer.set_result([])
        return outer

    children = []
    by_arg = {}
    for arg in coros_or_futures:
        key = id(arg)
        if key in by_arg:
            fut = by_arg[key]
        else:
            fut = ensure_future(arg, loop=loop)
            by_arg[key] = fut
        children.append(fut)

    outer = _GatheringFuture(children, loop=loop)
    count = 0
    finished = 0

    def on_child_done(fut):
        nonlocal finished
        finished += 1
        if outer.done():
            return
        if not return_exceptions:
            if fut.cancelled():
                outer.set_exception(fut._make_cancelled_error())
                return
            exc = fut.exception()
            if exc is not None:
                outer.set_exception(exc)
                return
        if finished == count:
            results = []
            for child in children:
                if child.cancelled():
                    results.append(child._make_cancelled_error())
                elif child.exception() is not None:
                    results.append(child.exception())
                else:
                    results.append(child.result())
            if outer._cancel_requested:
                outer.set_exception(CancelledError())
            else:
                outer.set_result(results)

    count = len(by_arg)
    for fut in by_arg.values():
        fut.add_done_callback(on_child_done)
    return outer


def shield(arg):
    inner = ensure_future(arg)
    if inner.done():
        return inner
    loop = inner._loop
    outer = loop.create_future()

    def on_inner_done(inner):
        if outer.cancelled():
            return
        if inner.cancelled():
            outer.cancel()
        elif inner.exception() is not None:
            outer.set_exception(inner.exception())
        else:
            outer.set_result(inner.result())

    inner.add_done_callback(on_inner_done)
    return outer


async def wait_for(fut, timeout):
    loop = get_running_loop()
    if timeout is None:
        return await fut
    fut = ensure_future(fut, loop=loop)
    if timeout <= 0 and fut.done():
        return fut.result()

    waiter = loop.create_future()

    def wake(_=None):
        if not waiter.done():
            waiter.set_result(None)

    handle = loop.call_later(timeout, wake)
    fut.add_done_callback(wake)
    try:
        try:
            await waiter
        except CancelledError:
            fut.remove_done_callback(wake)
            fut.cancel()
            raise
        if fut.done():
            return fut.result()
        # timed out: cancel the awaitable and wait for it to finish
        fut.remove_done_callback(wake)
        fut.cancel()
        finished = loop.create_future()
        fut.add_done_callback(lambda _: finished.done() or finished.set_result(None))
        await finished
        if fut.cancelled():
            raise TimeoutError()
        return fut.result()
    finally:
        handle.cancel()


FIRST_COMPLETED = "FIRST_COMPLETED"
FIRST_EXCEPTION = "FIRST_EXCEPTION"
ALL_COMPLETED = "ALL_COMPLETED"


def _release_waiter(waiter, *args):
    if not waiter.done():
        waiter.set_result(None)


async def wait(fs, *, timeout=None, return_when=ALL_COMPLETED):
    if isfuture(fs) or iscoroutine(fs):
        raise TypeError(f"expect a list of futures, not {type(fs).__name__}")
    if not fs:
        raise ValueError("Set of Tasks/Futures is empty.")
    if return_when not in (FIRST_COMPLETED, FIRST_EXCEPTION, ALL_COMPLETED):
        raise ValueError(f"Invalid return_when value: {return_when}")
    fs = set(fs)
    if any(iscoroutine(f) for f in fs):
        raise TypeError("Passing coroutines is forbidden, use tasks explicitly.")
    loop = get_running_loop()
    waiter = loop.create_future()
    timeout_handle = None
    if timeout is not None:
        timeout_handle = loop.call_later(timeout, _release_waiter, waiter)
    counter = len(fs)

    def on_completion(f):
        nonlocal counter
        counter -= 1
        if (counter <= 0 or return_when == FIRST_COMPLETED or
                return_when == FIRST_EXCEPTION and (not f.cancelled() and f.exception() is not None)):
            if timeout_handle is not None:
                timeout_handle.cancel()
            if not waiter.done():
                waiter.set_result(None)

    for f in fs:
        f.add_done_callback(on_completion)
    try:
        await waiter
    finally:
        if timeout_handle is not None:
            timeout_handle.cancel()
        for f in fs:
            f.remove_done_callback(on_completion)

    done, pending = set(), set()
    for f in fs:
        if f.done():
            done.add(f)
        else:
            pending.add(f)
    return done, pending


def as_completed(fs, *, timeout=None):
    if isfuture(fs) or iscoroutine(fs):
        raise TypeError(f"expect an iterable of futures, not {type(fs).__name__}")
    done = Queue()
    loop = get_event_loop()
    todo = {ensure_future(f, loop=loop) for f in set(fs)}
    timeout_handle = None

    def on_timeout():
        for f in todo:
            f.remove_done_callback(on_completion)
            done.put_nowait(None)
        todo.clear()

    def on_completion(f):
        if not todo:
            return
        todo.remove(f)
        done.put_nowait(f)
        if not todo and timeout_handle is not None:
            timeout_handle.cancel()

    async def wait_for_one():
        f = await done.get()
        if f is None:
            raise TimeoutError
        return f.result()

    for f in todo:
        f.add_done_callback(on_completion)
    if todo and timeout is not None:
        timeout_handle = loop.call_later(timeout, on_timeout)
    for _ in range(len(todo)):
        yield wait_for_one()


_TIMEOUT_CREATED = "created"
_TIMEOUT_ENTERED = "active"
_TIMEOUT_EXPIRING = "expiring"
_TIMEOUT_EXPIRED = "expired"
_TIMEOUT_EXITED = "finished"


class Timeout:
    """async with asyncio.timeout(delay): cancels the task at the deadline, the CancelledError
    becomes a TimeoutError when it leaves the block."""

    def __init__(self, when):
        self._state = _TIMEOUT_CREATED
        self._timeout_handler = None
        self._task = None
        self._when = when
        self._cancelling = 0

    def when(self):
        return self._when

    def reschedule(self, when):
        if self._state != _TIMEOUT_ENTERED:
            if self._state == _TIMEOUT_CREATED:
                raise RuntimeError("Timeout has not been entered")
            raise RuntimeError(f"Cannot change state of {self._state} Timeout")
        self._when = when
        if self._timeout_handler is not None:
            self._timeout_handler.cancel()
        if when is None:
            self._timeout_handler = None
        else:
            loop = get_running_loop()
            if when <= loop.time():
                self._timeout_handler = loop.call_soon(self._on_timeout)
            else:
                self._timeout_handler = loop.call_at(when, self._on_timeout)

    def expired(self):
        return self._state in (_TIMEOUT_EXPIRING, _TIMEOUT_EXPIRED)

    def __repr__(self):
        info = ""
        if self._state == _TIMEOUT_ENTERED:
            when = round(self._when, 3) if self._when is not None else None
            info = f" when={when}"
        return f"<Timeout [{self._state}]{info}>"

    async def __aenter__(self):
        if self._state != _TIMEOUT_CREATED:
            raise RuntimeError("Timeout has already been entered")
        task = current_task()
        if task is None:
            raise RuntimeError("Timeout should be used inside a task")
        self._state = _TIMEOUT_ENTERED
        self._task = task
        self._cancelling = task.cancelling()
        self.reschedule(self._when)
        return self

    async def __aexit__(self, exc_type, exc_val, exc_tb):
        if self._timeout_handler is not None:
            self._timeout_handler.cancel()
            self._timeout_handler = None
        if self._state == _TIMEOUT_EXPIRING:
            self._state = _TIMEOUT_EXPIRED
            if self._task.uncancel() <= self._cancelling and exc_type is CancelledError:
                raise TimeoutError from exc_val
        elif self._state == _TIMEOUT_ENTERED:
            self._state = _TIMEOUT_EXITED
        return None

    def _on_timeout(self):
        self._task.cancel()
        self._state = _TIMEOUT_EXPIRING
        self._timeout_handler = None


def timeout(delay):
    loop = get_running_loop()
    return Timeout(loop.time() + delay if delay is not None else None)


def timeout_at(when):
    return Timeout(when)


async def to_thread(func, /, *args, **kwargs):
    """func(*args, **kwargs) in a new VM on another thread (threads.spawn): func crosses by
    name (a function defined at the top level of a module), the arguments and the result are
    copied. In a build without threads it runs in the loop's thread (blocking the loop)."""
    import threads
    if not threads.available:
        return func(*args, **kwargs)
    return await threads.spawn(func, *args, **kwargs).join_async()


class TaskGroup:
    """async with TaskGroup() as tg: tg.create_task(...) waits for the tasks; the first error
    cancels the others, the errors are raised as an exception group."""

    def __init__(self):
        self._tasks = []
        self._errors = []
        self._loop = None
        self._aborting = False
        self._waiter = None
        self._entered = False
        self._exiting = False

    async def __aenter__(self):
        if self._entered:
            raise RuntimeError(f"TaskGroup {self!r} has already been entered")
        self._entered = True
        self._loop = get_running_loop()
        return self

    def create_task(self, coro, *, name=None, context=None):
        if not self._entered:
            raise RuntimeError(f"TaskGroup {self!r} has not been entered")
        if self._exiting and not self._tasks:
            raise RuntimeError(f"TaskGroup {self!r} is finished")
        if self._aborting:
            raise RuntimeError(f"TaskGroup {self!r} is shutting down")
        task = self._loop.create_task(coro, name=name)
        self._tasks.append(task)
        task.add_done_callback(self._on_task_done)
        return task

    def _abort(self):
        self._aborting = True
        for task in self._tasks:
            if not task.done():
                task.cancel()

    def _on_task_done(self, task):
        self._tasks.remove(task)
        if not task.cancelled() and task.exception() is not None:
            self._errors.append(task.exception())
            if not self._aborting:
                self._abort()
        if self._waiter is not None and not self._tasks and not self._waiter.done():
            self._waiter.set_result(True)

    async def __aexit__(self, et, exc, tb):
        self._exiting = True
        if exc is not None and not self._aborting:
            self._abort()
        while self._tasks:
            self._waiter = self._loop.create_future()
            try:
                await self._waiter
            except CancelledError:
                if not self._aborting:
                    self._abort()
            self._waiter = None
        if exc is not None and not isinstance(exc, CancelledError):
            self._errors.append(exc)
        if self._errors:
            errors = self._errors
            self._errors = None
            raise BaseExceptionGroup("unhandled errors in a TaskGroup", errors)
        return None


# Synchronization primitives
# --------------------------

class Event:
    def __init__(self):
        self._waiters = []
        self._value = False

    def is_set(self):
        return self._value

    def set(self):
        if not self._value:
            self._value = True
            for fut in self._waiters:
                if not fut.done():
                    fut.set_result(True)

    def clear(self):
        self._value = False

    async def wait(self):
        if self._value:
            return True
        fut = get_running_loop().create_future()
        self._waiters.append(fut)
        try:
            await fut
            return True
        finally:
            self._waiters.remove(fut)


class Lock:
    def __init__(self):
        self._waiters = []
        self._locked = False

    def locked(self):
        return self._locked

    async def acquire(self):
        if not self._locked and all(w.cancelled() for w in self._waiters):
            self._locked = True
            return True
        fut = get_running_loop().create_future()
        self._waiters.append(fut)
        try:
            try:
                await fut
            finally:
                self._waiters.remove(fut)
        except CancelledError:
            if not self._locked:
                self._wake_up_first()
            raise
        self._locked = True
        return True

    def release(self):
        if not self._locked:
            raise RuntimeError("Lock is not acquired.")
        self._locked = False
        self._wake_up_first()

    def _wake_up_first(self):
        for fut in self._waiters:
            if not fut.done():
                fut.set_result(True)
                break

    async def __aenter__(self):
        await self.acquire()
        return None

    async def __aexit__(self, exc_type, exc, tb):
        self.release()


class Semaphore:
    def __init__(self, value=1):
        if value < 0:
            raise ValueError("Semaphore initial value must be >= 0")
        self._value = value
        self._waiters = []

    def locked(self):
        return self._value == 0

    async def acquire(self):
        while self._value <= 0:
            fut = get_running_loop().create_future()
            self._waiters.append(fut)
            try:
                await fut
            finally:
                self._waiters.remove(fut)
        self._value -= 1
        return True

    def release(self):
        self._value += 1
        for fut in self._waiters:
            if not fut.done():
                fut.set_result(True)
                break

    async def __aenter__(self):
        await self.acquire()
        return None

    async def __aexit__(self, exc_type, exc, tb):
        self.release()


class BoundedSemaphore(Semaphore):
    def __init__(self, value=1):
        self._bound_value = value
        super().__init__(value)

    def release(self):
        if self._value >= self._bound_value:
            raise ValueError("BoundedSemaphore released too many times")
        super().release()


class Queue:
    def __init__(self, maxsize=0):
        self._maxsize = maxsize
        self._queue = []
        self._getters = []
        self._putters = []
        self._unfinished_tasks = 0
        self._finished = Event()
        self._finished.set()

    def __repr__(self):
        return f"<Queue maxsize={self._maxsize!r} qsize={len(self._queue)}>"

    @property
    def maxsize(self):
        return self._maxsize

    def qsize(self):
        return len(self._queue)

    def empty(self):
        return not self._queue

    def full(self):
        if self._maxsize <= 0:
            return False
        return len(self._queue) >= self._maxsize

    def _wakeup_next(self, waiters):
        while waiters:
            waiter = waiters.pop(0)
            if not waiter.done():
                waiter.set_result(None)
                break

    async def put(self, item):
        while self.full():
            putter = get_running_loop().create_future()
            self._putters.append(putter)
            try:
                await putter
            except BaseException:
                putter.cancel()
                if putter in self._putters:
                    self._putters.remove(putter)
                if not self.full() and not putter.cancelled():
                    self._wakeup_next(self._putters)
                raise
        return self.put_nowait(item)

    def put_nowait(self, item):
        if self.full():
            raise QueueFull
        self._queue.append(item)
        self._unfinished_tasks += 1
        self._finished.clear()
        self._wakeup_next(self._getters)

    async def get(self):
        while self.empty():
            getter = get_running_loop().create_future()
            self._getters.append(getter)
            try:
                await getter
            except BaseException:
                getter.cancel()
                if getter in self._getters:
                    self._getters.remove(getter)
                if not self.empty() and not getter.cancelled():
                    self._wakeup_next(self._getters)
                raise
        return self.get_nowait()

    def get_nowait(self):
        if self.empty():
            raise QueueEmpty
        item = self._queue.pop(0)
        self._wakeup_next(self._putters)
        return item

    def task_done(self):
        if self._unfinished_tasks <= 0:
            raise ValueError("task_done() called too many times")
        self._unfinished_tasks -= 1
        if self._unfinished_tasks == 0:
            self._finished.set()

    async def join(self):
        if self._unfinished_tasks > 0:
            await self._finished.wait()


# threads: awaiting channels and threads (src/rvm/threads.cpp)
# ------------------------------------------------------------

async def _wait_native(obj, writing=False):
    # until obj (a threads.Channel or Thread) may be ready, without blocking the loop: obj
    # posts the watch id to the inbox of _loop (from the thread that makes it ready)
    loop = get_running_loop()
    future = loop.create_future()
    watch_id = loop._watch(future)
    try:
        if obj._watch(watch_id, writing):
            await future
    finally:
        loop._unwatch(watch_id)
        obj._unwatch(watch_id)


async def _channel_recv(channel):
    while True:
        ok, value = channel._try_recv()
        if ok:
            return value
        await _wait_native(channel)


async def _channel_send(channel, value):
    while not channel._try_send(value):
        await _wait_native(channel, True)


async def _thread_join(thread):
    await _wait_native(thread)
    return thread.join()


# Streams: TCP connections on the I/O of the loop (libuv; the Network capability)
# ------------------------------------------------------------------------------

_DEFAULT_LIMIT = 2 ** 16
_HIGH_WATER = 2 ** 16


class IncompleteReadError(EOFError):
    def __init__(self, partial, expected):
        r_expected = "undefined" if expected is None else repr(expected)
        super().__init__(f"{len(partial)} bytes read on a total of {r_expected} expected bytes")
        self.partial = partial
        self.expected = expected


class LimitOverrunError(Exception):
    def __init__(self, message, consumed):
        super().__init__(message)
        self.consumed = consumed


class _IOWatch:
    # the readiness of a handle of the loop, awaited by _wait_native
    def __init__(self, handle):
        self._handle = handle

    def _watch(self, watch_id, writing=False):
        return _loop.io_watch(self._handle, writing, watch_id)

    def _unwatch(self, watch_id):
        _loop.io_unwatch(self._handle, watch_id)


class StreamReader:
    def __init__(self, limit=_DEFAULT_LIMIT, loop=None):
        if limit <= 0:
            raise ValueError("Limit cannot be <= 0")
        self._limit = limit
        self._buffer = bytearray()
        self._eof = False
        self._exception = None
        self._handle = None  # the connection it reads from (None: fed by feed_data)
        self._waiter = None
        self._reading = False

    def __repr__(self):
        info = ["StreamReader"]
        if self._buffer:
            info.append(f"{len(self._buffer)} bytes")
        if self._eof:
            info.append("eof")
        return "<{}>".format(" ".join(info))

    def exception(self):
        return self._exception

    def set_exception(self, exc):
        self._exception = exc
        self._wake()

    def _wake(self):
        if self._waiter is not None and not self._waiter.done():
            self._waiter.set_result(None)

    def feed_data(self, data):
        if not data:
            return
        self._buffer.extend(data)
        self._wake()

    def feed_eof(self):
        self._eof = True
        self._wake()

    def at_eof(self):
        return self._eof and not self._buffer

    async def _fill(self, func_name="read"):
        # more bytes in the buffer, or the end of the stream
        if self._exception is not None:
            raise self._exception
        if self._reading or self._waiter is not None:
            raise RuntimeError(f"{func_name}() called while another coroutine is already waiting for incoming data")
        self._reading = True
        try:
            await self._fill_once()
        finally:
            self._reading = False

    async def _fill_once(self):
        if self._handle is None:
            self._waiter = get_running_loop().create_future()
            try:
                await self._waiter
            finally:
                self._waiter = None
            return
        while True:
            data = _loop.io_read(self._handle, 65536)
            if data is not None:
                if data:
                    self._buffer.extend(data)
                else:
                    self._eof = True
                return
            await _wait_native(_IOWatch(self._handle))

    async def read(self, n=-1):
        if self._exception is not None:
            raise self._exception
        if n == 0:
            return b""
        if n < 0:
            while not self._eof:
                await self._fill()
            data = bytes(self._buffer)
            self._buffer.clear()
            return data
        if not self._buffer and not self._eof:
            await self._fill()
        data = bytes(self._buffer[:n])
        del self._buffer[:n]
        return data

    async def readline(self):
        sep = b"\n"
        try:
            return await self.readuntil(sep)
        except IncompleteReadError as e:
            return e.partial
        except LimitOverrunError as e:
            if self._buffer.startswith(sep, e.consumed):
                del self._buffer[:e.consumed + len(sep)]
            else:
                self._buffer.clear()
            raise ValueError(e.args[0])

    async def readuntil(self, separator=b"\n"):
        seplen = len(separator)
        if seplen == 0:
            raise ValueError("Separator should be at least one-byte string")
        if self._exception is not None:
            raise self._exception
        offset = 0
        while True:
            pos = self._buffer.find(separator, offset)
            if pos != -1:
                break
            offset = max(0, len(self._buffer) + 1 - seplen)
            if offset > self._limit:
                raise LimitOverrunError("Separator is not found, and chunk exceed the limit", offset)
            if self._eof:
                chunk = bytes(self._buffer)
                self._buffer.clear()
                raise IncompleteReadError(chunk, None)
            await self._fill("readuntil")
        if pos > self._limit:
            raise LimitOverrunError("Separator is found, but chunk is longer than limit", pos)
        chunk = bytes(self._buffer[:pos + seplen])
        del self._buffer[:pos + seplen]
        return chunk

    async def readexactly(self, n):
        if n < 0:
            raise ValueError("readexactly size can not be less than zero")
        if self._exception is not None:
            raise self._exception
        if n == 0:
            return b""
        while len(self._buffer) < n:
            if self._eof:
                incomplete = bytes(self._buffer)
                self._buffer.clear()
                raise IncompleteReadError(incomplete, n)
            await self._fill("readexactly")
        data = bytes(self._buffer[:n])
        del self._buffer[:n]
        return data

    def __aiter__(self):
        return self

    async def __anext__(self):
        line = await self.readline()
        if line == b"":
            raise StopAsyncIteration
        return line


class StreamWriter:
    """The writing side of a connection (it is its own transport: close, is_closing,
    get_extra_info)."""

    def __init__(self, handle, reader, loop):
        self._handle = handle
        self._reader = reader
        self._loop = loop
        self._closing = False

    def __repr__(self):
        return f"<StreamWriter handle={self._handle}{' closing' if self._closing else ''}>"

    @property
    def transport(self):
        return self

    def get_loop(self):
        return self._loop

    def write(self, data):
        if not isinstance(data, (bytes, bytearray, memoryview)):
            raise TypeError(f"data argument must be a bytes-like object, not {type(data).__name__!r}")
        if self._closing or not data:
            return
        _loop.io_write(self._handle, bytes(data))

    def writelines(self, data):
        for chunk in data:
            self.write(chunk)

    def can_write_eof(self):
        return True

    def write_eof(self):
        if not self._closing:
            _loop.io_shutdown(self._handle)

    def get_extra_info(self, name, default=None):
        if name in ("peername", "sockname"):
            try:
                return _loop.io_address(self._handle, name == "peername")
            except OSError:
                return default
        return default

    def is_closing(self):
        return self._closing

    def close(self):
        # the pending writes are sent first
        if not self._closing:
            self._closing = True
            _loop.io_close(self._handle)

    def __del__(self):
        # a connection nobody closed is closed when the writer is finalized (python also emits
        # a ResourceWarning, ignored by default)
        if not self._closing:
            self.close()

    async def wait_closed(self):
        while _loop.io_write_pending(self._handle) > 0:
            await _wait_native(_IOWatch(self._handle), True)

    async def drain(self):
        if self._reader is not None and self._reader._exception is not None:
            raise self._reader._exception
        if self._closing:
            await sleep(0)
            raise ConnectionResetError("Connection lost")
        while _loop.io_write_pending(self._handle) > _HIGH_WATER:
            await _wait_native(_IOWatch(self._handle), True)
        _loop.io_check(self._handle)


class _ServerSocket:
    def __init__(self, handle):
        self._handle = handle

    def getsockname(self):
        return _loop.io_address(self._handle, False)

    def __repr__(self):
        host, port = self.getsockname()[:2]
        return f"<asyncio.TransportSocket laddr=({host!r}, {port})>"


class Server:
    def __init__(self, loop, handle, client_connected_cb, limit):
        self._loop = loop
        self._handle = handle
        self._client_connected_cb = client_connected_cb
        self._limit = limit
        self._accepting = None  # the task accepting the connections
        self._serving_forever = None

    def __repr__(self):
        return f"<Server sockets={self.sockets!r}>"

    def get_loop(self):
        return self._loop

    def is_serving(self):
        return self._accepting is not None

    @property
    def sockets(self):
        if self._handle is None:
            return ()
        return (_ServerSocket(self._handle),)

    def close(self):
        if self._handle is None:
            return
        if self._accepting is not None:
            self._accepting.cancel()
            self._accepting = None
        _loop.io_close(self._handle)
        self._handle = None
        if self._serving_forever is not None and not self._serving_forever.done():
            self._serving_forever.cancel()
            self._serving_forever = None

    async def start_serving(self):
        self._start()
        await sleep(0)

    def _start(self):
        if self._handle is not None and self._accepting is None:
            self._accepting = self._loop.create_task(self._accept())

    async def serve_forever(self):
        if self._serving_forever is not None:
            raise RuntimeError(f"server {self!r} is already being awaited on serve_forever()")
        if self._handle is None:
            raise RuntimeError(f"server {self!r} is closed")
        self._start()
        self._serving_forever = self._loop.create_future()
        try:
            await self._serving_forever
        except CancelledError:
            try:
                self.close()
                await self.wait_closed()
            finally:
                raise
        finally:
            self._serving_forever = None

    async def wait_closed(self):
        # the listening socket is closed by close(); the connections are the handlers' own
        await sleep(0)

    async def __aenter__(self):
        return self

    async def __aexit__(self, *exc):
        self.close()
        await self.wait_closed()

    async def _accept(self):
        handle = self._handle
        while True:
            client = _loop.tcp_accept(handle)
            if client < 0:
                await _wait_native(_IOWatch(handle))
                continue
            reader = StreamReader(limit=self._limit)
            reader._handle = client
            writer = StreamWriter(client, reader, self._loop)
            result = self._client_connected_cb(reader, writer)
            if iscoroutine(result):
                self._loop.create_task(result)


async def open_connection(host=None, port=None, *, limit=_DEFAULT_LIMIT, **kwds):
    loop = get_running_loop()
    handle = _loop.tcp_connect(host, port)
    try:
        await _wait_native(_IOWatch(handle), True)
        _loop.io_check(handle)
    except BaseException:
        _loop.io_close(handle)
        raise
    reader = StreamReader(limit=limit)
    reader._handle = handle
    return reader, StreamWriter(handle, reader, loop)


async def start_server(client_connected_cb, host=None, port=None, *, limit=_DEFAULT_LIMIT,
                       backlog=100, start_serving=True, **kwds):
    loop = get_running_loop()
    handle = _loop.tcp_listen(host, port if port is not None else 0, backlog)
    server = Server(loop, handle, client_connected_cb, limit)
    if start_serving:
        server._start()
    return server


# asyncio.run
# -----------

def _cancel_all_tasks(loop):
    tasks = [task for task in loop._tasks if not task.done()]
    if not tasks:
        return
    for task in tasks:
        task.cancel()
    loop.run_until_complete(gather(*tasks, return_exceptions=True))


def run(main, *, debug=None):
    if _running_loop is not None:
        raise RuntimeError("asyncio.run() cannot be called from a running event loop")
    if not iscoroutine(main):
        raise ValueError(f"a coroutine was expected, got {main!r}")
    loop = new_event_loop()
    set_event_loop(loop)
    try:
        return loop.run_until_complete(main)
    finally:
        try:
            _cancel_all_tasks(loop)
        finally:
            set_event_loop(None)
            loop.close()
)PY";

TValue module_asyncio(VM& vm, TValue, CallArgs const&) {
    std::string error;
    Proto*      proto = compile_source(vm, asyncio_source, "<frozen asyncio>", error);
    if (proto == nullptr) {
        vm.raise(vm.b.ImportError, "cannot compile module 'asyncio': " + error);
    }
    vm.protos.push_back(proto);
    Module* mod = vm.new_module("asyncio");
    Pin     pin(vm, {TValue::object(mod)});
    vm.call(TValue::object(vm.new_closure(proto, mod->globals)), {});
    return TValue::object(mod);
}

}  // namespace rvm
}  // namespace lython
