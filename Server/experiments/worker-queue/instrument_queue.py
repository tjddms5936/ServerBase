"""Apply the opt-in per-worker queue counters to a staged server source copy."""

from pathlib import Path
import re

def one(data, pattern, replacement):
    result, count = re.subn(pattern, replacement, data, flags=re.DOTALL)
    if count != 1:
        raise ValueError(f"Expected one instrumentation match for {pattern!r}, found {count}")
    return result

def literal(data, old, new, count=1):
    actual = data.count(old)
    if actual != count:
        raise ValueError(f"Expected {count} instrumentation matches for {old!r}, found {actual}")
    return data.replace(old, new)

def instrument_server(dst):
    base = dst / "ServerBase"
    (base / "WorkerQueueMetrics.h").write_bytes(Path(__file__).with_name("WorkerQueueMetrics.h").read_bytes())

    path = base / "IOCPWorkerPool.h"
    h = path.read_bytes()
    h = literal(h, b'#include "IocpCore.h"', b'#include "IocpCore.h"\n#include <chrono>')
    h = one(h, rb"(\t\tDWORD dwBytes = 0;)(\r?\n)", lambda m:
        m[1] + m[2] + b"\t\tstd::chrono::steady_clock::time_point firstEnqueuedAt{};" + m[2])
    h = literal(h, b"void EnqueueToWorker(int32 _i32WorkerID, IocpEvent* _pEvent, DWORD _dwNumOfBytes);",
        b"void EnqueueToWorker(int32 _i32WorkerID, IocpEvent* _pEvent, DWORD _dwNumOfBytes,\n"
        b"\t\tstd::chrono::steady_clock::time_point firstEnqueuedAt = {});")
    h = literal(h, b"void DispatchOrForward(int32 _i32WorkerID, IocpEvent* _pEvent, DWORD _dwNumOfBytes);",
        b"void DispatchOrForward(int32 _i32WorkerID, const stIocpCompletion& completion);")
    path.write_bytes(h)

    path = base / "IOCPWorkerPool.cpp"
    cs = path.read_bytes()
    cs = literal(cs, b'#include "Session.h"', b'#include "Session.h"\n#include "WorkerQueueMetrics.h"')
    cs = literal(cs, b"m_stopLogicWorkers = false;", b"worker_queue_metrics::batchLimit = IOCP_WORKER_QUEUE_BATCH_SIZE;\n\tm_stopLogicWorkers = false;")
    for name in (b"IO", b"Logic"):
        line = b'\tstd::cout << "[IOCPWorker] ' + name + b' thread Exit.\\n";'
        cs = literal(cs, line, b"\tworker_queue_metrics::MergeThread();\n" + line)
    cs = one(cs, rb"(\t\t\}\r?\n)(\r?\n)(\t\t// [^\r\n]+\r?\n#if IOCP_WORKER_QUEUE_BATCH_SIZE == 0\r?\n\t\twhile \(!local.empty\(\)\))",
        lambda m: m[1] + m[2] +
        b"#if IOCP_WORKER_QUEUE_BATCH_SIZE == 0\n\t\tworker_queue_metrics::RecordBatch(local.size());\n"
        b"#else\n\t\tworker_queue_metrics::RecordBatch(count);\n#endif\n\n" + m[3])
    cs = literal(cs, b"DispatchOrForward(i32_LogicWorkerID, completion.pEvent, completion.dwBytes);",
        b"DispatchOrForward(i32_LogicWorkerID, completion);")
    cs = literal(cs, b"DispatchOrForward(i32_LogicWorkerID, local[i].pEvent, local[i].dwBytes);",
        b"DispatchOrForward(i32_LogicWorkerID, local[i]);")
    cs = literal(cs, b"void IOCPWorkerPool::EnqueueToWorker(int32 _i32WorkerID, IocpEvent* _pEvent, DWORD _dwNumOfBytes)",
        b"void IOCPWorkerPool::EnqueueToWorker(int32 _i32WorkerID, IocpEvent* _pEvent, DWORD _dwNumOfBytes,\n"
        b"\tworker_queue_metrics::TimePoint firstEnqueuedAt)")
    cs = one(cs, rb"\t\{\r?\n\t\tlock_guard<mutex> lock\(queue.m_mutex\);\r?\n\t\tqueue.dqPending.push_back\(\{ _pEvent, _dwNumOfBytes \}\);\r?\n\t\}\r?\n\tqueue.m_cv.notify_one\(\);",
        lambda m:
            b"\tconst auto waitStart = worker_queue_metrics::Clock::now();\n"
            b"\tworker_queue_metrics::TimePoint lockAcquired;\n"
            b"\t{\n\t\tlock_guard<mutex> lock(queue.m_mutex);\n"
            b"\t\tlockAcquired = worker_queue_metrics::Clock::now();\n"
            b"\t\tif (firstEnqueuedAt == worker_queue_metrics::TimePoint{})\n"
            b"\t\t\tfirstEnqueuedAt = lockAcquired;\n"
            b"\t\tqueue.dqPending.push_back({ _pEvent, _dwNumOfBytes, firstEnqueuedAt });\n\t}\n"
            b"\tqueue.m_cv.notify_one();\n"
            b"\t++worker_queue_metrics::threadStats.enqueueLocks;\n"
            b"\tworker_queue_metrics::threadStats.enqueueWait.Record(lockAcquired - waitStart);")
    cs = literal(cs, b"void IOCPWorkerPool::DispatchOrForward(int32 _i32WorkerID, IocpEvent* _pEvent, DWORD _dwNumOfBytes)",
        b"void IOCPWorkerPool::DispatchOrForward(int32 _i32WorkerID, const stIocpCompletion& completion)")
    cs = one(cs, rb"(void IOCPWorkerPool::DispatchOrForward\(int32 _i32WorkerID, const stIocpCompletion& completion\)\r?\n\{\r?\n)", lambda m:
        m[1] + b"\tIocpEvent* _pEvent = completion.pEvent;\n\tconst DWORD _dwNumOfBytes = completion.dwBytes;\n")
    start = cs.index(b"void IOCPWorkerPool::DispatchOrForward")
    finish = cs.index(b"int32 IOCPWorkerPool::SelectLogicWorker", start)
    method = literal(cs[start:finish], b"EnqueueToWorker(bound, _pEvent, _dwNumOfBytes);",
        b"++worker_queue_metrics::threadStats.forwarded;\n"
        b"\t\tEnqueueToWorker(bound, _pEvent, _dwNumOfBytes, completion.firstEnqueuedAt);")
    method, n = re.subn(rb"(?m)^(\t+)pOwner->Dispatch\(_pEvent, _dwNumOfBytes\);", lambda m:
        m[1] + b"worker_queue_metrics::RecordDispatch(completion.firstEnqueuedAt);\n" + m[0], method)
    if n != 2:
        raise ValueError(f"Expected two dispatch call sites, found {n}")
    path.write_bytes(cs[:start] + method + cs[finish:])

    path = dst / "Server" / "main.cpp"
    main = literal(path.read_bytes(), b'#include "ServerSession.h"',
        b'#include "ServerSession.h"\n#include "../ServerBase/WorkerQueueMetrics.h"')
    main = literal(main, b"    const auto stopStarted =",
        b"    if (!worker_queue_metrics::WriteReport())\n"
        b"        std::cerr << \"[Server] Could not save worker queue metrics.\" << std::endl;\n"
        b"    const auto stopStarted =")
    path.write_bytes(main)
