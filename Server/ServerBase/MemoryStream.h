#pragma once
#include <string_view>
class OutputMemoryStream
{
public:
	OutputMemoryStream() = default;
	// 외부 버퍼 모드에서는 송신 슬랩에서 예약한 구간에만 기록한다.
	OutputMemoryStream(char* destination, std::size_t capacity)
		: m_Destination(destination), m_Capacity(capacity)
	{
		if (!m_Destination)
			throw std::invalid_argument("output buffer is null");
	}
	~OutputMemoryStream() = default;
	OutputMemoryStream(const OutputMemoryStream&) = delete;
	OutputMemoryStream& operator=(const OutputMemoryStream&) = delete;


public:
	// -------------------------
	// 인터페이스 Write
	// -------------------------
	template<typename... Args>
	void Serialize(const Args&... args)
	{
		(WriteDispatch(args), ...);
	}

	// 기본 생성자로 만든 스트림은 기존처럼 벡터에서 결과를 읽는다.
	const vector<uint8>& GetBuffer() const { return m_Buffer; }
	std::size_t GetSize() const { return m_Size; }

	// 길이 계산과 실제 기록에서 같은 문자열 제한과 길이 필드 크기를 사용한다.
	static std::size_t GetSerializedStringSize(std::string_view value)
	{
		constexpr std::size_t maxLen = std::numeric_limits<uint16_t>::max();
		assert(value.size() <= maxLen);
		if (value.size() > maxLen)
			throw std::length_error("string_view length over uint16_Maximum");
		return sizeof(uint16_t) + value.size();
	}

private:
	// -------------------------
	// 기본 타입 Write
	// -------------------------
	template<typename T, typename = std::enable_if_t<std::is_trivially_copyable_v<T>>>
	void WriteOne(const T& value)
	{
		const T temp = ToNetworkEndian(value);
		AppendBytes(&temp, sizeof(temp));
	}

	void Write(std::string_view value)
	{
		const auto length = static_cast<uint16_t>(GetSerializedStringSize(value) - sizeof(uint16_t));
		WriteOne(length);
		AppendBytes(value.data(), length);
	}

	// 필드 데이터를 선택된 저장 공간에 기록하고 실제 기록한 길이를 갱신한다.
	void AppendBytes(const void* source, std::size_t bytes)
	{
		if (bytes == 0)
			return;

		if (m_Destination)
		{
			if (bytes > m_Capacity - m_Size)
				throw std::length_error("serialized data exceeds reserved send buffer");
			std::memcpy(m_Destination + m_Size, source, bytes);
		}
		else
		{
			m_Buffer.resize(m_Size + bytes);
			std::memcpy(m_Buffer.data() + m_Size, source, bytes);
		}
		m_Size += bytes;
	}
	
	template<typename T>
	T ToNetworkEndian(const T& value)
	{

		// float/doule : endian 변환 안 함
		T temp = value;

		if constexpr (std::is_enum_v<T>)
		{
			using U = std::underlying_type_t<T>;
			return static_cast<T>(ToNetworkEndian(static_cast<U>(value)));
		}
		else if constexpr (std::is_integral_v<T> && sizeof(T) == 2)
		{
			temp = static_cast<T>(htons(static_cast<uint16>(value)));
		}
		else if constexpr (std::is_integral_v<T> && sizeof(T) == 4)
		{
			temp = static_cast<T>(htonl(static_cast<uint32>(value)));
		}
		else if constexpr (std::is_integral_v<T> && sizeof(T) == 8)
		{
			uint64 u = static_cast<uint64>(value);
			#if defined(_WIN32)
			u = _byteswap_uint64(u);
			#else 
			u = htobe64(u);
			#endif
			 
			temp = static_cast<T>(u);
		}

		return temp;
	}

	// template<typename T, typename = std::enable_if_t<std::is_enum_v<T>>>
	template<typename T, typename = std::enable_if_t<std::is_trivially_copyable_v<T>>>
	void WriteDispatch(const T& v)
	{
		WriteOne(v);
	}

	void WriteDispatch(std::string_view sv)
	{
		Write(sv);
	}

private:
	vector<uint8> m_Buffer;
	char* m_Destination = nullptr;
	std::size_t m_Capacity = 0;
	std::size_t m_Size = 0;
};

class InputMemoryStream
{
public:
	InputMemoryStream(const uint8* data, ullong size)
		: m_Data(data), m_size(size), m_offset(0) {}

	~InputMemoryStream() = default;
	InputMemoryStream(const InputMemoryStream&) = delete;
	InputMemoryStream& operator=(const InputMemoryStream&) = delete;

private:
	// 위치 관련
	ullong Offset() const { return m_offset; }
	ullong Size() const { return m_size; }
	ullong Remaining() const { return (m_offset <= m_size) ? (m_size - m_offset) : 0; }

	bool CanRead(ullong n) const { return Remaining() >= n; }

public:
	// -------------------------
	// 인터페이스 Read
	// -------------------------
	template<typename... Args>
	bool DeSerialize(Args&... args)
	{
		// 하나라도 실패하면 false
		return (ReadDispatch(args) && ...);
	}

	ullong GetRemainingSize() const { return Remaining(); }

private:
	template<typename T, typename = std::enable_if_t<std::is_trivially_copyable_v<T>>>
	bool ReadOne(T& value)
	{
		if (!CanRead(sizeof(T)))
			return false;

		memcpy(&value, m_Data + m_offset, sizeof(T));
		m_offset += sizeof(T);

		// 엔디안 역변환
		value = FromNetworkEndian(value);
		return true;
	}

	bool Read(std::string& value)
	{
		uint16 len = 0;
		if (!ReadOne(len))
			return false;
		if (!CanRead(len))
			return false;

		value.assign(reinterpret_cast<const char* const>(m_Data + m_offset), len);
		m_offset += len;
		return true;
	}

	template<typename T>
	T FromNetworkEndian(const T& value)
	{

		// float/doule : endian 변환 안 함
		T temp = value;

		if constexpr (std::is_enum_v<T>)
		{
			using U = std::underlying_type_t<T>;
			return static_cast<T>(FromNetworkEndian(static_cast<U>(value)));
		}
		else if constexpr (std::is_integral_v<T> && sizeof(T) == 2)
		{
			temp = static_cast<T>(ntohs(static_cast<uint16>(value)));
		}
		else if constexpr (std::is_integral_v<T> && sizeof(T) == 4)
		{
			temp = static_cast<T>(ntohl(static_cast<uint32>(value)));
		}
		else if constexpr (std::is_integral_v<T> && sizeof(T) == 8)
		{
			uint64 u = static_cast<uint64>(value);
#if defined(_WIN32)
			u = _byteswap_uint64(u);
#else 
			u = be64toh(u);
#endif

			temp = static_cast<T>(u);
		}

		return temp;
	}

	bool ReadDispatch(std::string& s)
	{
		return Read(s);
	}

	template<typename T, typename = std::enable_if_t<std::is_trivially_copyable_v<T>>>
	bool ReadDispatch(T& v)
	{
		return ReadOne(v);
	}

private:
	const uint8* m_Data = nullptr;
	ullong m_size = 0;
	ullong m_offset = 0;
};