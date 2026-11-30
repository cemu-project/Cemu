#include "Cafe/HW/Latte/Renderer/GamepadRTPStream/GamepadRTPStream.h"
#include "config/CemuConfig.h"
#include "util/highresolutiontimer/HighResolutionTimer.h"
#include "util/Socket/Socket.h"
#include <array>
#include <atomic>
#include <cstring>
#include <memory>
#include <mutex>
#include <random>

#include "Cafe/HW/Latte/Renderer/GamepadRTPStream/Platform.h"

namespace
{
constexpr int32_t kRtpPayloadSize = 1200;
constexpr uint8_t kRtpPayloadType = 96;

std::atomic<uint64_t> s_lastCaptureUs{};

void WriteU16BigEndian(uint8_t* destination, uint16_t value)
{
	destination[0] = static_cast<uint8_t>(value >> 8);
	destination[1] = static_cast<uint8_t>(value);
}

void WriteU32BigEndian(uint8_t* destination, uint32_t value)
{
	destination[0] = static_cast<uint8_t>(value >> 24);
	destination[1] = static_cast<uint8_t>(value >> 16);
	destination[2] = static_cast<uint8_t>(value >> 8);
	destination[3] = static_cast<uint8_t>(value);
}

class RTPPacketSender
{
public:
	RTPPacketSender()
		: m_address(ResolveAddress()),
		  m_port(static_cast<uint16_t>(GetConfig().rtp_port)),
		  m_ssrc(CreateSsrc())
	{
	}

	void SendNAL(const uint8_t* nal, size_t size, uint64_t timestampUs, bool marker)
	{
		if (!nal || size == 0)
			return;

		const uint32_t timestamp = static_cast<uint32_t>(timestampUs * 90000 / 1000000);
		std::scoped_lock lock(m_sendMutex);

		if (size <= kRtpPayloadSize)
		{
			std::array<uint8_t, 12 + kRtpPayloadSize> packet{};
			WriteHeader(packet.data(), timestamp, marker);
			std::memcpy(packet.data() + 12, nal, size);
			m_socket.SendTo(m_address, m_port, packet.data(), 12 + size);
			return;
		}

		const uint8_t fuIndicator = (nal[0] & 0xE0) | 28;
		const uint8_t nalType = nal[0] & 0x1F;
		const uint8_t* fragment = nal + 1;
		size_t remaining = size - 1;
		bool first = true;

		while (remaining)
		{
			const size_t fragmentSize = std::min<size_t>(remaining, kRtpPayloadSize - 2);
			const bool last = fragmentSize == remaining;

			std::array<uint8_t, 12 + kRtpPayloadSize> packet{};
			WriteHeader(packet.data(), timestamp, marker && last);
			packet[12] = fuIndicator;
			packet[13] = nalType | (first ? 0x80 : 0) | (last ? 0x40 : 0);
			std::memcpy(packet.data() + 14, fragment, fragmentSize);
			m_socket.SendTo(m_address, m_port, packet.data(), 14 + fragmentSize);

			fragment += fragmentSize;
			remaining -= fragmentSize;
			first = false;
		}
	}

private:
	static uint32_t CreateSsrc()
	{
		std::random_device randomDevice;
		return randomDevice();
	}

	static SocketIPv4 ResolveAddress()
	{
		const auto address = UDPSocket::Resolve(GetConfig().rtp_address.GetValue());
		if (address)
			return *address;
		cemuLog_log(LogType::Force, "RTP: unable to resolve destination {}",
			GetConfig().rtp_address.GetValue());
		return 0;
	}

	void WriteHeader(uint8_t* header, uint32_t timestamp, bool marker)
	{
		header[0] = 0x80;
		header[1] = kRtpPayloadType | (marker ? 0x80 : 0);
		WriteU16BigEndian(header + 2, m_sequence++);
		WriteU32BigEndian(header + 4, timestamp);
		WriteU32BigEndian(header + 8, m_ssrc);
	}

	UDPSocket m_socket;
	SocketIPv4 m_address;
	uint16_t m_port;
	uint32_t m_ssrc;
	uint16_t m_sequence{};
	std::mutex m_sendMutex;
};

std::unique_ptr<RTPPacketSender> s_packetSender;
std::mutex s_packetSenderMutex;
}

namespace GamepadRTPStream
{
bool ShouldCaptureFrame()
{
	if (!GetConfig().host_gamepad_screen_rtp)
		return false;

	const uint64_t frameIntervalUs =
		1000000 / std::max<sint32>(GetConfig().rtp_fps, 1) - 1000;
	const uint64_t now = HighResolutionTimer::ticksToMicroseconds(
		HighResolutionTimer::now().getTick());
	uint64_t previous = s_lastCaptureUs.load(std::memory_order_relaxed);
	if (frameIntervalUs > 0 && (now < previous || now - previous < frameIntervalUs))
		return false;

	return s_lastCaptureUs.compare_exchange_strong(
		previous, now, std::memory_order_relaxed, std::memory_order_relaxed);
}

void Shutdown()
{
	Platform::Shutdown();
	{
		std::scoped_lock lock(s_packetSenderMutex);
		s_packetSender.reset();
	}
}

void SubmitFrame(std::vector<uint8>&& rgbData, int32_t width, int32_t height)
{
	if (!GetConfig().host_gamepad_screen_rtp || rgbData.empty() || width <= 0 || height <= 0)
		return;
	Platform::SubmitFrame(std::move(rgbData), width, height);
}

void SendNAL(const uint8_t* nal, size_t size, uint64_t timestampUs, bool marker)
{
	{
		std::scoped_lock lock(s_packetSenderMutex);
		if (!s_packetSender)
			s_packetSender = std::make_unique<RTPPacketSender>();
		s_packetSender->SendNAL(nal, size, timestampUs, marker);
	}
}

void SubmitMetalFrame(MetalRenderer* renderer, MTL::Texture* texture)
{
	Platform::SubmitMetalFrame(renderer, texture);
}
}
