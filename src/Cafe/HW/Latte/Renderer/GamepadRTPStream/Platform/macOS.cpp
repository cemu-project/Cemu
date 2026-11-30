#include "Cafe/HW/Latte/Renderer/GamepadRTPStream/Platform.h"
#include "Cafe/HW/Latte/Renderer/GamepadRTPStream/GamepadRTPStream.h"
#include "util/helpers/helpers.h"
#include "util/highresolutiontimer/HighResolutionTimer.h"

#include <CoreMedia/CMBlockBuffer.h>
#include <CoreMedia/CMSampleBuffer.h>
#include <CoreVideo/CVPixelBuffer.h>
#include <VideoToolbox/VideoToolbox.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <unordered_map>

// ffmpeg too big so we're using VideoToolbox for HW encoding on macOS

namespace
{
	class MetalVideoToolboxStream
	{
	  public:
		MetalVideoToolboxStream()
			: m_width(GetConfig().rtp_width),
			  m_height(GetConfig().rtp_height),
			  m_fps(std::max<sint32>(GetConfig().rtp_fps, 1)),
			  m_bitrateKbps(std::max<sint32>(GetConfig().rtp_bitrate_kbps, 100))
		{
			InitializeSession();
		}

		~MetalVideoToolboxStream()
		{
			m_stopping = true;
			{
				std::scoped_lock lock(m_encodeMutex);
				if (m_session)
				{
					VTCompressionSessionCompleteFrames(m_session, kCMTimeInvalid);
					VTCompressionSessionInvalidate(m_session);
					CFRelease(m_session);
					m_session = nullptr;
				}
			}

			std::unique_lock lock(m_shutdownMutex);
			const bool callbacksFinished = m_shutdownCondition.wait_for(lock,
				std::chrono::seconds(5),
				[this]() { return m_activeEncodeCallbacks.load() == 0; });
			if (!callbacksFinished)
				cemuLog_log(LogType::Force,
					"RTP: timed out waiting for VideoToolbox encode callbacks");
		}

		// Submit the frame to encode, called from screenshot function in the rendering loop
		void Submit(std::vector<uint8>&& rgbData, int32_t sourceWidth, int32_t sourceHeight)
		{
			if (m_stopping || rgbData.empty() || sourceWidth <= 0 || sourceHeight <= 0)
				return;

			// create pixel buffer to hold the frame data
			CVPixelBufferRef pixelBuffer = nullptr;
			CVReturn status = CVPixelBufferCreate(
				kCFAllocatorDefault, m_width, m_height,
				kCVPixelFormatType_32BGRA, nullptr, &pixelBuffer);

			if (status != kCVReturnSuccess || !pixelBuffer)
				return;

			if (CVPixelBufferLockBaseAddress(pixelBuffer, 0) != kCVReturnSuccess)
			{
				CVPixelBufferRelease(pixelBuffer);
				return;
			}

			// copy RGB data into the pixel buffer, converting to BGRA format
			uint8_t* destination = static_cast<uint8_t*>(CVPixelBufferGetBaseAddress(pixelBuffer));
			const size_t destinationStride = CVPixelBufferGetBytesPerRow(pixelBuffer);

			for (int32_t y = 0; y < m_height; ++y)
			{
				const int32_t sourceY = y * sourceHeight / m_height;
				uint8_t* destinationRow = destination + y * destinationStride;
				for (int32_t x = 0; x < m_width; ++x)
				{
					const int32_t sourceX = x * sourceWidth / m_width;
					const size_t sourceOffset = (static_cast<size_t>(sourceY) * sourceWidth + sourceX) * 3;

					destinationRow[x * 4] = rgbData[sourceOffset + 2];
					destinationRow[x * 4 + 1] = rgbData[sourceOffset + 1];
					destinationRow[x * 4 + 2] = rgbData[sourceOffset];
					destinationRow[x * 4 + 3] = 255;
				}
			}
			CVPixelBufferUnlockBaseAddress(pixelBuffer, 0);

			// create timestamp for the frame based on current time
			const uint64_t nowUs = HighResolutionTimer::ticksToMicroseconds(
				HighResolutionTimer::now().getTick());
			const CMTime timestamp = CMTimeMake(static_cast<int64_t>(nowUs), 1000000);
			CVPixelBufferRetain(pixelBuffer);

			CFMutableDictionaryRef frameProperties = nullptr;
			const uint64_t frameIndex = m_encodedFrameIndex++;
			// force an i-frame once per second
			if (frameIndex % m_fps == 0)
			{
				frameProperties = CFDictionaryCreateMutable(
					kCFAllocatorDefault, 1,
					&kCFTypeDictionaryKeyCallBacks,
					&kCFTypeDictionaryValueCallBacks);
				CFDictionarySetValue(frameProperties,
									 kVTEncodeFrameOptionKey_ForceKeyFrame,
									 kCFBooleanTrue);
			}

			OSStatus result;
			{
				std::scoped_lock lock(m_encodeMutex);
				if (m_stopping || !m_session)
				{
					CVPixelBufferRelease(pixelBuffer);
					CVPixelBufferRelease(pixelBuffer);
					if (frameProperties)
						CFRelease(frameProperties);
					return;
				}
				// now let's encode the frame
				RegisterEncodeCallback(pixelBuffer);
				result = VTCompressionSessionEncodeFrame(
					m_session, pixelBuffer, timestamp, kCMTimeInvalid,
					frameProperties, pixelBuffer, nullptr);
			}

			if (frameProperties)
				CFRelease(frameProperties);

			if (result != noErr)
			{
				const bool callbackAlreadyClaimed = CancelEncodeCallback(pixelBuffer);
				if (callbackAlreadyClaimed)
					CVPixelBufferRelease(pixelBuffer);
				else
				{
					CVPixelBufferRelease(pixelBuffer);
					CVPixelBufferRelease(pixelBuffer);
				}
			}
			else
			{
				CVPixelBufferRelease(pixelBuffer);
			}
		}

	  private:
		static CFNumberRef CreateNumber(int32_t value)
		{
			return CFNumberCreate(kCFAllocatorDefault, kCFNumberSInt32Type, &value);
		}

		bool InitializeSession()
		{
			// init source attributes for  pixel buffer

			CFMutableDictionaryRef sourceAttributes = CFDictionaryCreateMutable(
				kCFAllocatorDefault, 0,
				&kCFTypeDictionaryKeyCallBacks,
				&kCFTypeDictionaryValueCallBacks);
			CFNumberRef pixelFormat = CreateNumber(kCVPixelFormatType_32BGRA);
			CFNumberRef width = CreateNumber(m_width);
			CFNumberRef height = CreateNumber(m_height);

			CFDictionarySetValue(sourceAttributes,
								 kCVPixelBufferPixelFormatTypeKey, pixelFormat);
			CFDictionarySetValue(sourceAttributes,
								 kCVPixelBufferWidthKey, width);
			CFDictionarySetValue(sourceAttributes,
								 kCVPixelBufferHeightKey, height);

			CFRelease(pixelFormat);
			CFRelease(width);
			CFRelease(height);

			// create compression session
			const OSStatus status = VTCompressionSessionCreate(
				kCFAllocatorDefault, m_width, m_height,
				kCMVideoCodecType_H264, nullptr, sourceAttributes,
				nullptr, &OnEncodedFrame, this, &m_session);
			CFRelease(sourceAttributes);

			// check if the session was created successfully
			if (status != noErr || !m_session)
			{
				cemuLog_log(LogType::Force,
							"RTP: failed to create VideoToolbox session: {}", status);
				return false;
			}

			// real time encoding, disable frame reordering and set profile level
			SetSessionProperty(kVTCompressionPropertyKey_RealTime, kCFBooleanTrue);
			SetSessionProperty(kVTCompressionPropertyKey_AllowFrameReordering, kCFBooleanFalse);
			SetSessionProperty(kVTCompressionPropertyKey_ProfileLevel,
							   kVTProfileLevel_H264_Baseline_AutoLevel);

			// set bitrate, frame rate and keyframe interval
			CFNumberRef bitrate = CreateNumber(m_bitrateKbps * 1000);
			SetSessionProperty(kVTCompressionPropertyKey_AverageBitRate, bitrate);
			CFRelease(bitrate);

			CFNumberRef fps = CreateNumber(m_fps);
			SetSessionProperty(kVTCompressionPropertyKey_ExpectedFrameRate, fps);
			CFRelease(fps);

			CFNumberRef keyframeInterval = CreateNumber(m_fps);
			SetSessionProperty(kVTCompressionPropertyKey_MaxKeyFrameInterval, keyframeInterval);
			CFRelease(keyframeInterval);

			// prepare compression session
			if (VTCompressionSessionPrepareToEncodeFrames(m_session) != noErr)
			{
				VTCompressionSessionInvalidate(m_session);
				CFRelease(m_session);
				m_session = nullptr;
				return false;
			}

			// now we log
			cemuLog_log(LogType::Force,
						"RTP: streaming gamepad screen at {}x{}, {} fps to {}:{} using VideoToolbox",
						m_width, m_height, m_fps, GetConfig().rtp_address.GetValue(),
						static_cast<uint16_t>(GetConfig().rtp_port));
			return true;
		}

		void SetSessionProperty(CFStringRef key, CFTypeRef value)
		{
			const OSStatus status = VTSessionSetProperty(m_session, key, value);
			if (status != noErr)
				cemuLog_log(LogType::Force, "RTP: failed to set VideoToolbox property: {}", status);
		}

		static void OnEncodedFrame(void* context, void* sourceFrameRefCon,
								   OSStatus status, VTEncodeInfoFlags,
								   CMSampleBufferRef sampleBuffer)
		{ // check if encoding was successful
			auto* stream = static_cast<MetalVideoToolboxStream*>(context);
			if (sourceFrameRefCon)
				CVPixelBufferRelease(static_cast<CVPixelBufferRef>(sourceFrameRefCon));

			if (status != noErr || !sampleBuffer || stream->m_stopping)
			{
				if (status != noErr && !stream->m_encodeErrorLogged)
				{
					stream->m_encodeErrorLogged = true;
					cemuLog_log(LogType::Force, "RTP: VideoToolbox encode failed: {}", status);
				}
				stream->ClaimEncodeCallback(sourceFrameRefCon);
				return;
			}

			// send encoded buffer to the RTP stream
			stream->SendSampleBuffer(sampleBuffer);
			stream->ClaimEncodeCallback(sourceFrameRefCon);
		}

		void RegisterEncodeCallback(CVPixelBufferRef pixelBuffer)
		{
			{
				std::scoped_lock lock(m_shutdownMutex);
				m_pendingEncodeCallbacks.emplace(pixelBuffer, true);
				++m_activeEncodeCallbacks;
			}
		}

		bool CancelEncodeCallback(CVPixelBufferRef pixelBuffer)
		{
			bool callbackAlreadyClaimed = false;
			{
				std::scoped_lock lock(m_shutdownMutex);
				if (m_pendingEncodeCallbacks.erase(pixelBuffer) > 0)
					--m_activeEncodeCallbacks;
				else
					callbackAlreadyClaimed = true;
			}
			m_shutdownCondition.notify_all();
			return callbackAlreadyClaimed;
		}

		void ClaimEncodeCallback(void* sourceFrameRefCon)
		{
			{
				std::scoped_lock lock(m_shutdownMutex);
				if (m_pendingEncodeCallbacks.erase(sourceFrameRefCon) > 0)
					--m_activeEncodeCallbacks;
			}
			m_shutdownCondition.notify_all();
		}

		void SendSampleBuffer(CMSampleBufferRef sampleBuffer)
		{
			// get block buffer from the sample buffer
			CMBlockBufferRef blockBuffer = CMSampleBufferGetDataBuffer(sampleBuffer);
			if (!blockBuffer)
				return;

			// get presentation timestamp in microseconds
			const CMTime presentationTime = CMSampleBufferGetPresentationTimeStamp(sampleBuffer);
			const uint64_t timestampUs = static_cast<uint64_t>(
				std::max(CMTimeGetSeconds(presentationTime), 0.0) * 1000000.0);

			// check if the frame is a keyframe
			CFArrayRef attachments = CMSampleBufferGetSampleAttachmentsArray(sampleBuffer, false);
			bool keyframe = true;
			if (attachments && CFArrayGetCount(attachments) > 0)
			{
				CFDictionaryRef attachment = static_cast<CFDictionaryRef>(CFArrayGetValueAtIndex(attachments, 0));
				keyframe = !CFDictionaryContainsKey(attachment, kCMSampleAttachmentKey_NotSync);
			}

			// if the frame is a keyframe, send the H.264 parameter sets first
			if (keyframe)
			{
				CMFormatDescriptionRef format = CMSampleBufferGetFormatDescription(sampleBuffer);
				size_t parameterSetCount = 0;

				// get the number of H.264 parameter sets in the format description
				CMVideoFormatDescriptionGetH264ParameterSetAtIndex(
					format, 0, nullptr, nullptr, &parameterSetCount, nullptr);

				for (size_t index = 0; index < parameterSetCount; ++index)
				{
					const uint8_t* parameterSet = nullptr;
					size_t parameterSetSize = 0;

					// get the H.264 parameter set at the specified index
					CMVideoFormatDescriptionGetH264ParameterSetAtIndex(
						format, index, &parameterSet, &parameterSetSize, nullptr, nullptr);

					// send the parameter set as a NAL unit
					if (parameterSet && parameterSetSize)
						GamepadRTPStream::SendNAL(parameterSet, parameterSetSize, timestampUs, false);
				}
			}

			size_t blockBufferLength = 0;
			char* blockBufferData = nullptr;
			size_t blockBufferOffset = 0;

			// get a pointer to the raw H.264 data within the block buffer
			if (CMBlockBufferGetDataPointer(blockBuffer, 0, &blockBufferLength, nullptr, &blockBufferData) != kCMBlockBufferNoErr)
				return;

			// iterate over all NAL units in the block buffer
			while (blockBufferOffset + 4 <= blockBufferLength)
			{
				const auto* bytes = reinterpret_cast<const uint8_t*>(blockBufferData + blockBufferOffset);
				const size_t nalSize = (static_cast<size_t>(bytes[0]) << 24) |
									   (static_cast<size_t>(bytes[1]) << 16) |
									   (static_cast<size_t>(bytes[2]) << 8) | bytes[3];

				blockBufferOffset += 4;
				if (nalSize == 0 || nalSize > blockBufferLength - blockBufferOffset)
					break;

				// determine if this is the last NAL unit in the block buffer
				const bool marker = blockBufferOffset + nalSize == blockBufferLength;

				// send the NAL unit as an RTP packet
				GamepadRTPStream::SendNAL(bytes + 4, nalSize, timestampUs, marker);

				blockBufferOffset += nalSize;
			}
		}

		int32_t m_width;
		int32_t m_height;
		int32_t m_fps;
		int32_t m_bitrateKbps;
		uint64_t m_encodedFrameIndex{};
		std::mutex m_encodeMutex;
		std::mutex m_shutdownMutex;
		std::condition_variable m_shutdownCondition;
		std::atomic<uint32_t> m_activeEncodeCallbacks{};
		std::unordered_map<void*, bool> m_pendingEncodeCallbacks;
		std::atomic<bool> m_stopping{};
		VTCompressionSessionRef m_session{};
		bool m_encodeErrorLogged{};
	};

	std::shared_ptr<MetalVideoToolboxStream> s_worker;
	std::mutex s_workerMutex;
} // namespace

namespace GamepadRTPStream::Platform
{
	void Shutdown()
	{
		std::scoped_lock lock(s_workerMutex);
		s_worker.reset();
	}

	void SubmitFrame(std::vector<uint8>&& rgbData, int32_t width, int32_t height)
	{
		std::shared_ptr<MetalVideoToolboxStream> worker;
		{
			std::scoped_lock lock(s_workerMutex);
			if (!s_worker)
				s_worker = std::make_shared<MetalVideoToolboxStream>();
			worker = s_worker;
		}
		worker->Submit(std::move(rgbData), width, height);
	}
} // namespace GamepadRTPStream::Platform