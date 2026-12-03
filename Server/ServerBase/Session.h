#pragma once
#include "IocpCore.h"
#include "RecvBuffer.h"
#include "SendBuffer.h"
#include "Protocol.h"
#include "../FeatureExtraction/INetworkEventObserver.h"

enum class SessionType
{
	Server,
	Client
};

class Session : public IocpObject
{
public:
	Session(SOCKET socket, SessionType eSessionType);
	virtual ~Session();
	Session(const Session&) = delete;
	Session& operator=(const Session&) = delete;

	virtual HANDLE GetHandle() override { return reinterpret_cast<HANDLE>(m_socket); }
	virtual void Dispatch(IocpEvent* pIocpEvent, int32 numOfBytes = 0) override;

public:
	// 인터페이스
	// void Init(SOCKET socket);
	void Start(); // 초기 PostRecv
	void PostRecv(); // 비동기 수신 요청
	void OnRecv(DWORD numOfByptes); // 수신 완료 후 처리
	void OnRecv_v2(DWORD numOfByptes); // 수신 완료 후 처리
	void PostSend(const char* data, int32 len);
	void OnSend(DWORD numOfBytes);
	void OnSend2(DWORD numOfBytes, IocpEvent* pEvent);

	SOCKET GetSocket() const { return m_socket; }

	char* GetAcceptBuffer() { return m_acceptBuffer.get(); }
	void CloseSocket();
	void SetIocpCore(IocpCore* pCore) { m_pCore = pCore; }
	void SetNetworkEventObserver(shared_ptr<feature_extraction::INetworkEventObserver> observer) { m_NetworkEventObserver = observer; }
	uint64 GetSessionId() const { return m_ullSessionId; }

	// 송신 큐 & 인플라이트 1개 정책 도입으로 개선
	void SendPacket(const char* payload, int len);
	void SendPacket(IIocpPacket* packet);
	bool QueuePacketToWorker(const IIocpPacket& packet);

	// 세션 - 워커 고정
	bool TryBindWorker(int32 _i32WorkerID);
	int32 GetBoundWorkerID() const { return m_i32BoundWorkerID.load(); };
	bool IsMyWorker(int32 _i32WorkerID) const { return m_i32BoundWorkerID.load() == _i32WorkerID; }

	// 패킷 처리 가상 함수. 각 프로젝트에서 사용
	virtual void OnPacketReceived(PACKET_NUMBER pkgID, int32 pkgSize, InputMemoryStream& stream) = 0;

	// 더미 클라이언트 사용 임시 가상 함수
	virtual void Run() = 0;

protected:
	// 패킷 파싱 헬퍼 함수
	void ParsePackets();
	feature_extraction::NetworkEvent MakeNetworkEvent(feature_extraction::NetworkEventType type) const;
	void NotifyNetworkEvent(const feature_extraction::NetworkEvent& event) const;
	// 소켓 계층과 파생 프로토콜 처리기가 같은 형식으로 오류를 한 번 기록한다.
	void ReportProtocolError(const std::string& message, uint32 errorCode = 0, int32 packetId = -1, int32 packetSize = 0) const;

private:
	void enqueueSend(stSendItem&& item);
	void postNextSend();
	void PartialSend(IocpEvent* pEvent); // 부분 완료 대응
	void RetryRecv();

private:
	SOCKET m_socket;
	IocpCore* m_pCore = nullptr;
	uint64 m_ullSessionId = 0;
	shared_ptr<feature_extraction::INetworkEventObserver> m_NetworkEventObserver;
	mutable mutex m_socketCloseLock;
	RingRecvBuffer m_recvRingBuffer;
	// 링 끝을 넘는 프레임에만 세션별 임시 버퍼를 할당하고 같은 세션에서 재사용한다.
	std::unique_ptr<char[]> m_wrappedPacket;
	std::size_t m_wrappedPacketCapacity = 0;
	unique_ptr<char[]> m_acceptBuffer; // AcceptEx 전용 버퍼.

	SessionType m_SessionType;

	SendBufferPool m_SendPool{ 64 * 1024 };
	deque<stSendItem> m_SendQueue;
	atomic<bool> m_bSendInFlight{ false };
	atomic<ullong> m_ullPendingBytes{ 0 };

	// -1 : 아직 미할당, 그 외 : 세션을 담당할 워커 ID
	atomic<int32> m_i32BoundWorkerID{ -1 };

	atomic<bool>m_bBufferFull{ false };
	atomic<int64> m_i64RetryRecvTimestampSec{ 0 }; // 첫 재시도 타임스탬프(초)
};
