#include "Cafe/HW/Latte/Renderer/GamepadRTPStream/Platform.h"
#include "Cafe/HW/Latte/Renderer/GamepadRTPStream/GamepadRTPStream.h"
#include "Cafe/HW/Latte/Renderer/Metal/MetalRenderer.h"
#include "util/highresolutiontimer/HighResolutionTimer.h"

#import <CoreMedia/CoreMedia.h>
#import <CoreVideo/CoreVideo.h>
#import <Metal/Metal.h>
#import <VideoToolbox/VideoToolbox.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <unordered_map>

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
		m_shutdownCondition.wait_for(lock, std::chrono::seconds(5),
			[this]()
			{
				return m_activeCaptureCallbacks.load() == 0 &&
					   m_activeEncodeCallbacks.load() == 0;
			});

		if (m_computePipeline)
			m_computePipeline->release();
		if (m_computeFunction)
			m_computeFunction->release();
		if (m_computeLibrary)
			m_computeLibrary->release();
	}

	// submit frame, called from metal renderer's handle screenshot function
	void Submit(MetalRenderer* renderer, MTL::Texture* sourceTexture)
	{
		bool expected = false;
		if (!renderer || !sourceTexture || m_stopping ||
			!m_pendingCapture.compare_exchange_strong(expected, true))
			return;

		if (!InitializeComputePipeline(renderer->GetDevice()) ||
			!InitializeSession())
		{
			m_pendingCapture = false;
			return;
		}

		// create pixel buffer for the frame
		CFMutableDictionaryRef pixelAttributes = CFDictionaryCreateMutable(
			kCFAllocatorDefault, 0, &kCFTypeDictionaryKeyCallBacks,
			&kCFTypeDictionaryValueCallBacks);
		int32_t pixelFormatValue = kCVPixelFormatType_32BGRA;

		CFNumberRef pixelFormat =
			CFNumberCreate(kCFAllocatorDefault, kCFNumberSInt32Type,
				&pixelFormatValue);
		CFNumberRef width =
			CFNumberCreate(kCFAllocatorDefault, kCFNumberSInt32Type, &m_width);
		CFNumberRef height =
			CFNumberCreate(kCFAllocatorDefault, kCFNumberSInt32Type, &m_height);
		CFDictionarySetValue(pixelAttributes,
			kCVPixelBufferPixelFormatTypeKey,
			pixelFormat);

		CFDictionarySetValue(pixelAttributes, kCVPixelBufferWidthKey, width);
		CFDictionarySetValue(pixelAttributes, kCVPixelBufferHeightKey, height);
		CFDictionarySetValue(pixelAttributes,
			kCVPixelBufferMetalCompatibilityKey, kCFBooleanTrue);

		CFRelease(pixelFormat);
		CFRelease(width);
		CFRelease(height);

		CVPixelBufferRef pixelBuffer = nullptr;
		CVReturn status = CVPixelBufferCreate(
			kCFAllocatorDefault, m_width, m_height,
			kCVPixelFormatType_32BGRA, pixelAttributes, &pixelBuffer);
		CFRelease(pixelAttributes);

		// check if pixel buffer was created successfully
		if (status != kCVReturnSuccess || !pixelBuffer)
		{
			m_pendingCapture = false;
			return;
		}

		// create Metal texture from pixel buffer
		id<MTLDevice> device =
			(__bridge id<MTLDevice>)(void*)renderer->GetDevice();
		id<MTLTexture> source =
			(__bridge id<MTLTexture>)(void*)sourceTexture;
		MTLTextureDescriptor* destinationDescriptor =
			[MTLTextureDescriptor texture2DDescriptorWithPixelFormat:
				MTLPixelFormatBGRA8Unorm
				width:m_width height:m_height mipmapped:NO];
		destinationDescriptor.usage = MTLTextureUsageShaderWrite;
		destinationDescriptor.storageMode = MTLStorageModeShared;
		id<MTLTexture> destination =
			[device newTextureWithDescriptor:destinationDescriptor
				iosurface:CVPixelBufferGetIOSurface(pixelBuffer) plane:0];

		// check if texture created successfully
		if (!destination)
		{
			CVPixelBufferRelease(pixelBuffer);
			m_pendingCapture = false;
			return;
		}

		// encode compute shader
		id<MTLComputeCommandEncoder> encoder =
			(__bridge id<MTLComputeCommandEncoder>)
			(void*)renderer->GetComputeCommandEncoder();
		[encoder setComputePipelineState:
			(__bridge id<MTLComputePipelineState>)m_computePipeline];

		[encoder setTexture:source atIndex:0];
		[encoder setTexture:destination atIndex:1];

		// apply sRGB encoding if needed
		uint32_t applySRGBEncoding = LatteGPUState.drcBufferUsesSRGB ? 1 : 0;
		[encoder setBytes:&applySRGBEncoding length:sizeof(applySRGBEncoding)
			atIndex:0];

		// dispatch compute shader threads
		MTLSize threads = MTLSizeMake(
			m_width, m_height, 1);
		MTLSize threadsPerThreadgroup = MTLSizeMake(
			m_computePipeline->threadExecutionWidth(),
			std::max<NS::UInteger>(1,
				m_computePipeline->maxTotalThreadsPerThreadgroup() /
				m_computePipeline->threadExecutionWidth()),
			1);
		[encoder dispatchThreads:threads
			threadsPerThreadgroup:threadsPerThreadgroup];
		renderer->EndEncoding();

		const uint64_t submitTimestampUs =
			HighResolutionTimer::ticksToMicroseconds(
				HighResolutionTimer::now().getTick());
				
		MTL::CommandBuffer* cppCommandBuffer =
			renderer->GetCurrentCommandBuffer()->retain();
		id<MTLCommandBuffer> commandBuffer =
			(__bridge id<MTLCommandBuffer>)
			(void*)cppCommandBuffer;
		{
			std::scoped_lock lock(m_shutdownMutex);
			++m_activeCaptureCallbacks;
		}

		[commandBuffer addCompletedHandler:
			^(id<MTLCommandBuffer> completedBuffer)
			{
				if (completedBuffer.status == MTLCommandBufferStatusCompleted &&
					!m_stopping)
					EncodeCompletedFrame(pixelBuffer, submitTimestampUs);
				cppCommandBuffer->release();
				CVPixelBufferRelease(pixelBuffer);
				m_pendingCapture = false;
				{
					std::scoped_lock lock(m_shutdownMutex);
					--m_activeCaptureCallbacks;
				}
				m_shutdownCondition.notify_all();
			}];
		renderer->CommitCommandBuffer();
	}

private:
	static CFNumberRef CreateNumber(int32_t value)
	{
		return CFNumberCreate(kCFAllocatorDefault, kCFNumberSInt32Type, &value);
	}

	bool InitializeComputePipeline(MTL::Device* device)
	{ // apply srgb encoding and resize the texture
		if (m_computePipeline && m_computeDevice == device)
			return true;

		const char* source = R"(
			#include <metal_stdlib>
			using namespace metal;
			kernel void cemuRtpScale(
				texture2d<float, access::read> source [[texture(0)]],
				texture2d<float, access::write> destination [[texture(1)]],
				constant uint& applySRGBEncoding [[buffer(0)]],
				uint2 gid [[thread_position_in_grid]]) {
				uint2 size = uint2(destination.get_width(), destination.get_height());
				if (gid.x >= size.x || gid.y >= size.y)
					return;
				uint2 sample = min(
					uint2(gid.x * source.get_width() / size.x,
						  gid.y * source.get_height() / size.y),
					uint2(source.get_width() - 1, source.get_height() - 1));
				float4 color = source.read(sample);
				if (applySRGBEncoding) {
					for (uint channel = 0; channel < 3; ++channel) {
						float linear = color[channel];
						color[channel] = linear <= 0.0031308f
							? 12.92f * linear
							: 1.055f * pow(linear, 1.0f / 2.4f) - 0.055f;
					}
				}
				destination.write(color, gid);
			}
		)";

		NS::String* sourceString =
			NS::String::string(source, NS::UTF8StringEncoding);
		NS::Error* error = nullptr;
		m_computeLibrary = device->newLibrary(sourceString, nullptr, &error);
		if (!m_computeLibrary)
			return false;
		m_computeFunction = m_computeLibrary->newFunction(
			NS::String::string("cemuRtpScale", NS::UTF8StringEncoding));
		if (!m_computeFunction)
			return false;
		m_computePipeline =
			device->newComputePipelineState(m_computeFunction, &error);
		if (!m_computePipeline)
			return false;
		m_computeDevice = device;
		return true;
	}

	bool InitializeSession()
	{
		if (m_session)
			return true;

		// create source attributes for pixel buffer
		CFMutableDictionaryRef sourceAttributes =
			CFDictionaryCreateMutable(kCFAllocatorDefault, 0,
				&kCFTypeDictionaryKeyCallBacks,
				&kCFTypeDictionaryValueCallBacks);
		CFNumberRef pixelFormat = CreateNumber(kCVPixelFormatType_32BGRA);
		CFNumberRef width = CreateNumber(m_width);
		CFNumberRef height = CreateNumber(m_height);
		CFDictionarySetValue(sourceAttributes,
			kCVPixelBufferPixelFormatTypeKey, pixelFormat);
		CFDictionarySetValue(sourceAttributes, kCVPixelBufferWidthKey, width);
		CFDictionarySetValue(sourceAttributes, kCVPixelBufferHeightKey, height);
		CFRelease(pixelFormat);
		CFRelease(width);
		CFRelease(height);

		// create compression session with the source attributes
		const OSStatus status = VTCompressionSessionCreate(
			kCFAllocatorDefault, m_width, m_height,
			kCMVideoCodecType_H264, nullptr, sourceAttributes,
			nullptr, &OnEncodedFrame, this, &m_session);
		CFRelease(sourceAttributes);
		if (status != noErr || !m_session)
			return false;

		// set compression session properties
		SetSessionProperty(kVTCompressionPropertyKey_RealTime, kCFBooleanTrue);
		SetSessionProperty(kVTCompressionPropertyKey_AllowFrameReordering, kCFBooleanFalse);
		SetSessionProperty(kVTCompressionPropertyKey_ProfileLevel,
			kVTProfileLevel_H264_Baseline_AutoLevel);
		CFNumberRef bitrate = CreateNumber(m_bitrateKbps * 1000);
		SetSessionProperty(kVTCompressionPropertyKey_AverageBitRate, bitrate);
		CFRelease(bitrate);
		CFNumberRef fps = CreateNumber(m_fps);
		SetSessionProperty(kVTCompressionPropertyKey_ExpectedFrameRate, fps);
		CFRelease(fps);
		CFNumberRef keyframeInterval = CreateNumber(m_fps);
		SetSessionProperty(kVTCompressionPropertyKey_MaxKeyFrameInterval, keyframeInterval);
		CFRelease(keyframeInterval);

		// prepare compression session for encoding
		if (VTCompressionSessionPrepareToEncodeFrames(m_session) != noErr)
		{
			VTCompressionSessionInvalidate(m_session);
			CFRelease(m_session);
			m_session = nullptr;
			return false;
		}
		return true;
	}

	void SetSessionProperty(CFStringRef key, CFTypeRef value)
	{
		VTSessionSetProperty(m_session, key, value);
	}

	void EncodeCompletedFrame(CVPixelBufferRef pixelBuffer,
		uint64_t submitTimestampUs)
	{
		const CMTime timestamp = CMTimeMake(
			static_cast<int64_t>(submitTimestampUs), 1000000);
		CVPixelBufferRetain(pixelBuffer);

		CFMutableDictionaryRef frameProperties = nullptr;

		// do i frames once per second
		const uint64_t frameIndex = m_encodedFrameIndex++;
		if (frameIndex % m_fps == 0)
		{
			frameProperties = CFDictionaryCreateMutable(
				kCFAllocatorDefault, 1,
				&kCFTypeDictionaryKeyCallBacks,
				&kCFTypeDictionaryValueCallBacks);
			CFDictionarySetValue(frameProperties,
				kVTEncodeFrameOptionKey_ForceKeyFrame, kCFBooleanTrue);
		}

		OSStatus result;
		{
			std::scoped_lock lock(m_encodeMutex);
			if (m_stopping || !m_session)
			{
				CVPixelBufferRelease(pixelBuffer);
				if (frameProperties)
					CFRelease(frameProperties);
				return;
			}
			{
				std::scoped_lock shutdownLock(m_shutdownMutex);
				m_pendingEncodeCallbacks.emplace(pixelBuffer, true);
				++m_activeEncodeCallbacks;
			}

			result = VTCompressionSessionEncodeFrame(
				m_session, pixelBuffer, timestamp, kCMTimeInvalid,
				frameProperties, pixelBuffer, nullptr);
		}

		if (frameProperties)
			CFRelease(frameProperties);

		if (result != noErr)
		{
			CancelEncodeCallback(pixelBuffer);
			CVPixelBufferRelease(pixelBuffer);
		}
	}

	static void OnEncodedFrame(void* context, void* sourceFrameRefCon,
		OSStatus status, VTEncodeInfoFlags,
		CMSampleBufferRef sampleBuffer)
	{
		auto* stream = static_cast<MetalVideoToolboxStream*>(context);
		if (sourceFrameRefCon)
			CVPixelBufferRelease(
				static_cast<CVPixelBufferRef>(sourceFrameRefCon));

		if (status != noErr || !sampleBuffer)
		{
			stream->ClaimEncodeCallback(sourceFrameRefCon);
			return;
		}

		if (!stream->m_stopping)
			stream->SendSampleBuffer(sampleBuffer);

		stream->ClaimEncodeCallback(sourceFrameRefCon);
	}

	void ClaimEncodeCallback(void* sourceFrameRefCon)
	{
		std::scoped_lock lock(m_shutdownMutex);
		if (m_pendingEncodeCallbacks.erase(sourceFrameRefCon) > 0)
			--m_activeEncodeCallbacks;

		m_shutdownCondition.notify_all();
	}

	void CancelEncodeCallback(CVPixelBufferRef pixelBuffer)
	{
		std::scoped_lock lock(m_shutdownMutex);
		if (m_pendingEncodeCallbacks.erase(pixelBuffer) > 0)
			--m_activeEncodeCallbacks;

		m_shutdownCondition.notify_all();
	}

	void SendSampleBuffer(CMSampleBufferRef sampleBuffer)
	{
		CMBlockBufferRef blockBuffer =
			CMSampleBufferGetDataBuffer(sampleBuffer);
		if (!blockBuffer)
			return;

		const CMTime presentationTime =
			CMSampleBufferGetPresentationTimeStamp(sampleBuffer);
		const CMTime presentationTimeUs = CMTimeConvertScale(
			presentationTime, 1000000,
			kCMTimeRoundingMethod_RoundTowardZero);
		const uint64_t timestampUs =
			static_cast<uint64_t>(std::max<int64_t>(
				presentationTimeUs.value, 0));

		CFArrayRef attachments =
			CMSampleBufferGetSampleAttachmentsArray(sampleBuffer, false);
		bool keyframe = true;
		if (attachments && CFArrayGetCount(attachments) > 0)
		{
			CFDictionaryRef attachment =
				static_cast<CFDictionaryRef>(
					CFArrayGetValueAtIndex(attachments, 0));
			keyframe = !CFDictionaryContainsKey(
				attachment, kCMSampleAttachmentKey_NotSync);
		}

		if (keyframe)
		{
			CMFormatDescriptionRef format =
				CMSampleBufferGetFormatDescription(sampleBuffer);
			size_t parameterSetCount = 0;
			CMVideoFormatDescriptionGetH264ParameterSetAtIndex(
				format, 0, nullptr, nullptr, &parameterSetCount, nullptr);
			for (size_t index = 0; index < parameterSetCount; ++index)
			{
				const uint8_t* parameterSet = nullptr;
				size_t parameterSetSize = 0;
				CMVideoFormatDescriptionGetH264ParameterSetAtIndex(
					format, index, &parameterSet, &parameterSetSize,
					nullptr, nullptr);
				if (parameterSet && parameterSetSize)
					GamepadRTPStream::SendNAL(
						parameterSet, parameterSetSize, timestampUs, false);
			}
		}

		size_t blockBufferLength = 0;
		char* blockBufferData = nullptr;
		size_t blockBufferOffset = 0;

		// get a pointer to the block buffer data
		if (CMBlockBufferGetDataPointer(blockBuffer, 0,
				&blockBufferLength, nullptr, &blockBufferData) !=
			kCMBlockBufferNoErr)
			return;

		// iterate over NAL units in the block buffer
		while (blockBufferOffset + 4 <= blockBufferLength)
		{
			const auto* bytes =
				reinterpret_cast<const uint8_t*>(
					blockBufferData + blockBufferOffset);
			const size_t nalSize =
				(static_cast<size_t>(bytes[0]) << 24) |
				(static_cast<size_t>(bytes[1]) << 16) |
				(static_cast<size_t>(bytes[2]) << 8) |
				bytes[3];
			blockBufferOffset += 4;

			// check if the NAL unit is valid
			if (nalSize == 0 ||
				nalSize > blockBufferLength - blockBufferOffset)
				break;

			const bool marker =
				blockBufferOffset + nalSize == blockBufferLength;

			// send the NAL unit to the RTP stream
			GamepadRTPStream::SendNAL(
				bytes + 4, nalSize, timestampUs, marker);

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
	std::atomic<uint32_t> m_activeCaptureCallbacks{};
	std::atomic<uint32_t> m_activeEncodeCallbacks{};
	std::unordered_map<void*, bool> m_pendingEncodeCallbacks;
	std::atomic<bool> m_stopping{};
	std::atomic<bool> m_pendingCapture{};
	
	MTL::Device* m_computeDevice{};
	MTL::Library* m_computeLibrary{};
	MTL::Function* m_computeFunction{};
	MTL::ComputePipelineState* m_computePipeline{};
	VTCompressionSessionRef m_session{};
};

std::shared_ptr<MetalVideoToolboxStream> s_worker;
std::mutex s_workerMutex;
}

namespace GamepadRTPStream::Platform
{
void Shutdown()
{
	std::scoped_lock lock(s_workerMutex);
	s_worker.reset();
}

void SubmitFrame(std::vector<uint8>&&, int32_t, int32_t)
{
}

void SubmitMetalFrame(MetalRenderer* renderer, MTL::Texture* texture)
{
	std::shared_ptr<MetalVideoToolboxStream> worker;
	{
		std::scoped_lock lock(s_workerMutex);
		if (!s_worker)
			s_worker = std::make_shared<MetalVideoToolboxStream>();
		worker = s_worker;
	}
	worker->Submit(renderer, texture);
}
}
