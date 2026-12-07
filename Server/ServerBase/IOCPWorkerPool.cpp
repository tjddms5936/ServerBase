#include "pch.h"
#include "IOCPWorkerPool.h"
#include "Session.h"

#include <array>

// 1은 단건, 0은 큐 교환, 그 외 값은 한 번에 꺼낼 최대 개수다.
#ifndef IOCP_WORKER_QUEUE_BATCH_SIZE
#define IOCP_WORKER_QUEUE_BATCH_SIZE 1
#endif
static_assert(IOCP_WORKER_QUEUE_BATCH_SIZE >= 0 && IOCP_WORKER_QUEUE_BATCH_SIZE <= 1024,
    "WorkerQueueBatchSize must be between 0 and 1024");

thread_local int32 g_i32CurrentLogicWorkerID = -1;

IOCPWorkerPool::IOCPWorkerPool(IocpCore* pCore, int32 i32IoThreadCnt, int32 i32LogicThreadCount) :
	m_pCore(pCore), m_i32IoThreadCount(i32IoThreadCnt), m_i32LogicThreadCount(i32LogicThreadCount)
{
	m_vWorkerQueues.resize(m_i32LogicThreadCount);

	for (int i = 0; i < m_i32LogicThreadCount; ++i)
		m_vWorkerQueues[i] = make_unique<stWorkerQueue>();
}

IOCPWorkerPool::~IOCPWorkerPool()
{
	Stop();
}

int32 IOCPWorkerPool::GetCurrentLogicWorkerID()
{
	return g_i32CurrentLogicWorkerID;
}

void IOCPWorkerPool::Start()
{
	m_stopLogicWorkers = false;
	m_bRunning = true;

	for (int i = 0; i < m_i32LogicThreadCount; ++i)
	{
		m_vLogicThreads.emplace_back([this, i]()
			{
				this->LogicWorkerThreadLoop(i);
			});
	}

	for (int i = 0; i < m_i32IoThreadCount; ++i)
	{
		m_vIoThreads.emplace_back([this, i]()
			{
				this->IoWorkerThreadLoop(i);
			});
	}

	std::cout << "[IOCPWorkerPool] Started with " << m_i32LogicThreadCount << " Logic threads.\n";
	std::cout << "[IOCPWorkerPool] Started with " << m_i32IoThreadCount << " IO threads.\n";
#if IOCP_WORKER_QUEUE_BATCH_SIZE == 0
	std::cout << "[IOCPWorkerPool] Logic queue mode: swap\n";
#elif IOCP_WORKER_QUEUE_BATCH_SIZE == 1
	std::cout << "[IOCPWorkerPool] Logic queue mode: single\n";
#else
	std::cout << "[IOCPWorkerPool] Logic queue mode: batch (max "
		<< IOCP_WORKER_QUEUE_BATCH_SIZE << ")\n";
#endif
}

void IOCPWorkerPool::Stop()
{
	if (!m_bRunning.exchange(false))
		return;

	for (int i = 0; i < m_i32IoThreadCount; ++i)
		::PostQueuedCompletionStatus(m_pCore->GetHandle(), 0, 0, nullptr);

	for (auto& t : m_vIoThreads)
	{
		if (t.joinable())
			t.join();
	}

	// I/O 생산을 끝낸 뒤 공유 큐와 각 워커의 로컬 작업이 모두 비었는지 함께 확인한다.
	// 모든 큐 락을 잡은 상태에서 확인하므로 워커 간 전달도 빠뜨리지 않는다.
	vector<unique_lock<mutex>> locks;
	locks.reserve(m_vWorkerQueues.size());
	while (true)
	{
		for (const auto& queue : m_vWorkerQueues)
			locks.emplace_back(queue->m_mutex);

		const bool drained = std::all_of(m_vWorkerQueues.begin(), m_vWorkerQueues.end(),
			[](const auto& queue) { return queue->dqPending.empty() && !queue->m_processing; });
		if (drained)
			m_stopLogicWorkers = true;
		locks.clear();
		if (drained)
			break;

		std::this_thread::sleep_for(std::chrono::milliseconds(1));
	}

	for (const auto& queue : m_vWorkerQueues)
		queue->m_cv.notify_one();

	for (auto& t : m_vLogicThreads)
	{
		if (t.joinable())
			t.join();
	}

	m_vIoThreads.clear();
	m_vLogicThreads.clear();
}

void IOCPWorkerPool::IoWorkerThreadLoop(int32 i32_IoWorkerID)
{
	constexpr uint32 IocpPollTimeoutMs = 10;

	while (m_bRunning)
	{	
		DWORD bytes = 0;
		ULONG_PTR completionKey = 0;
		IocpEvent* pEvent = nullptr;

		if (!m_pCore->Dequeue(bytes, completionKey, pEvent, IocpPollTimeoutMs))
			continue;

		if (pEvent && pEvent->GetType() == IocpEvent::Type::Accept)
		{
			pEvent->m_stIoData.SetIoThreadID(i32_IoWorkerID);
		}

		int32 targetWorker = SelectLogicWorker(pEvent);
		EnqueueToWorker(targetWorker, pEvent, bytes);
	}

	std::cout << "[IOCPWorker] IO thread Exit.\n";
}

void IOCPWorkerPool::LogicWorkerThreadLoop(int32 i32_LogicWorkerID)
{
	g_i32CurrentLogicWorkerID = i32_LogicWorkerID;
	auto& queue = *m_vWorkerQueues[i32_LogicWorkerID];
#if IOCP_WORKER_QUEUE_BATCH_SIZE == 0
	deque<stIocpCompletion> local;
#else
	std::array<stIocpCompletion, IOCP_WORKER_QUEUE_BATCH_SIZE> local;
#endif

	while (true)
	{
#if IOCP_WORKER_QUEUE_BATCH_SIZE != 0
		std::size_t count = 0;
#endif
		{
			unique_lock<mutex> lock(queue.m_mutex);
			if (queue.dqPending.empty())
			{
				queue.m_processing = false;
				queue.m_cv.wait(lock, [this, &queue] {
					return m_stopLogicWorkers || !queue.dqPending.empty();
				});
			}
			if (queue.dqPending.empty())
				break;

			queue.m_processing = true;
#if IOCP_WORKER_QUEUE_BATCH_SIZE == 0
			// 직전 로컬 큐를 모두 처리했으므로 빈 큐와 공유 큐를 교환한다.
			local.swap(queue.dqPending);
#else
			count = std::min(local.size(), queue.dqPending.size());
			for (std::size_t i = 0; i < count; ++i)
			{
				local[i] = queue.dqPending.front();
				queue.dqPending.pop_front();
			}
#endif
		}

		// 핸들러 실행과 다른 워커로의 전달은 큐 락을 푼 뒤 FIFO 순서로 진행한다.
#if IOCP_WORKER_QUEUE_BATCH_SIZE == 0
		while (!local.empty())
		{
			const auto completion = local.front();
			local.pop_front();
			DispatchOrForward(i32_LogicWorkerID, completion.pEvent, completion.dwBytes);
		}
#else
		for (std::size_t i = 0; i < count; ++i)
			DispatchOrForward(i32_LogicWorkerID, local[i].pEvent, local[i].dwBytes);
#endif
	}
	g_i32CurrentLogicWorkerID = -1;
	std::cout << "[IOCPWorker] Logic thread Exit.\n";
}

void IOCPWorkerPool::EnqueueToWorker(int32 _i32WorkerID, IocpEvent* _pEvent, DWORD _dwNumOfBytes)
{
	if (_i32WorkerID < 0 || _i32WorkerID >= m_i32LogicThreadCount)
	{
		shared_ptr<IocpObject> pOwner = _pEvent->GetOwner();
		pOwner->Dispatch(_pEvent, _dwNumOfBytes);
		return;
	}

	stWorkerQueue& queue = *m_vWorkerQueues[_i32WorkerID];
	{
		lock_guard<mutex> lock(queue.m_mutex);
		queue.dqPending.push_back({ _pEvent, _dwNumOfBytes });
	}
	queue.m_cv.notify_one();
}

void IOCPWorkerPool::DispatchOrForward(int32 _i32WorkerID, IocpEvent* _pEvent, DWORD _dwNumOfBytes)
{
	shared_ptr<IocpObject> pOwner = _pEvent->GetOwner();
	shared_ptr<Session> pSession = dynamic_pointer_cast<Session>(pOwner);

	if (!pSession)
	{
		pOwner->Dispatch(_pEvent, _dwNumOfBytes);
		return;
	}

	int32 bound = pSession->GetBoundWorkerID();
	if (bound == -1)
	{
		if (pSession->TryBindWorker(_i32WorkerID))
			bound = _i32WorkerID;
		else
			bound = pSession->GetBoundWorkerID();
	}

	if (bound == -1)
		bound = _i32WorkerID;

	if (bound != _i32WorkerID)
	{
		EnqueueToWorker(bound, _pEvent, _dwNumOfBytes);
		return;
	}

	pOwner->Dispatch(_pEvent, _dwNumOfBytes);
}

int32 IOCPWorkerPool::SelectLogicWorker(IocpEvent* _pEvent)
{
	if (_pEvent == nullptr || m_i32LogicThreadCount <= 0)
		return 0;

	shared_ptr<IocpObject> pOwner = _pEvent->GetOwner();
	shared_ptr<Session> pSession = dynamic_pointer_cast<Session>(pOwner);

	if (pSession)
	{
		int32 bound = pSession->GetBoundWorkerID();
		if (bound >= 0)
			return bound;

		int32 candidate = static_cast<int32>(m_ui32LogicRoundRobin.fetch_add(1) % m_i32LogicThreadCount);
		if (pSession->TryBindWorker(candidate))
			return candidate;

		bound = pSession->GetBoundWorkerID();
		if (bound >= 0)
			return bound;
		
		return candidate;
	}

	return static_cast<int32>(m_ui32LogicRoundRobin.fetch_add(1) % m_i32LogicThreadCount);
}
