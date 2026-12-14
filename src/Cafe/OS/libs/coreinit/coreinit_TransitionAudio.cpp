#include "Cafe/OS/common/OSCommon.h"
#include "Cafe/CafeProcessState.h"
#include "Cafe/OS/libs/coreinit/coreinit_TransitionAudio.h"
#include "Cafe/OS/libs/coreinit/coreinit_SysHeap.h"
#include "Cafe/HW/Espresso/PPCState.h"
#include "audio/IAudioAPI.h"
#include "util/helpers/helpers.h"

#include <thread>

namespace coreinit
{
	// size of the buffer handed to the Wii U Menu. The real size is not known: a boot sound is a few seconds of
	// 48 kHz 16-bit stereo PCM (192000 bytes per second) plus an 8-byte header
	static constexpr uint32 TRANSITION_AUDIO_BUFFER_SIZE = 0x200000;
	static constexpr uint32 TRANSITION_AUDIO_BUFFER_SIZE_MIN = 0x100000;
	static constexpr uint32 TRANSITION_AUDIO_MAX_SECONDS = 30; // fade out after this, even if the new title has no audio yet

	// per process: the buffer is allocated from the calling title's system heap
	static MEMPTR<uint8> s_buffer;
	static uint32 s_bufferCapacity = 0;
	static uint32 s_audioSize = 0;

	/* host-side playback */

	struct TransitionAudioPlayback
	{
		std::vector<sint16> samples; // interleaved stereo, host byte order
		size_t loopFrame{0};
		bool loop{true}; // false: play once, then end
		std::atomic_bool fadeOutRequested{false};
		std::atomic_bool stopRequested{false};
		std::atomic_bool finished{false};
	};

	static std::mutex s_playbackMutex;
	static std::shared_ptr<TransitionAudioPlayback> s_playback;

	static void _PlaybackThread(std::shared_ptr<TransitionAudioPlayback> playback)
	{
		SetThreadName("TransitionAudio");
		constexpr sint32 sampleRate = 48000;
		constexpr sint32 channels = 2;
		constexpr sint32 bitsPerSample = 16;
		constexpr sint32 framesPerBlock = sampleRate / 10; // 100 ms
		AudioAPIPtr device;
		try
		{
			device = IAudioAPI::CreateDeviceFromConfig(IAudioAPI::AudioType::TV, sampleRate, channels, framesPerBlock, bitsPerSample);
		}
		catch (const std::runtime_error& ex)
		{
			cemuLog_log(LogType::Force, "Transition audio: unable to open the audio device ({})", ex.what());
		}
		if (!device)
		{
			playback->finished = true;
			return;
		}
		device->SetAudioDelayOverride(4);
		device->Play();

		const size_t frameCount = playback->samples.size() / channels;
		const uint64 maxFrames = (uint64)TRANSITION_AUDIO_MAX_SECONDS * sampleRate;
		const uint64 fadeOutFrames = sampleRate * 2; // 2 s, like the shader cache boot sound
		std::vector<sint16> block(framesPerBlock * channels);
		size_t readFrame = 0;
		uint64 playedFrames = 0;
		uint64 fadeOutFrame = 0;
		bool fading = false;
		bool endReached = false;
		while (!playback->stopRequested && !endReached)
		{
			while (device->NeedAdditionalBlocks())
			{
				if (!fading && (playback->fadeOutRequested || playedFrames >= maxFrames))
					fading = true;
				for (sint32 i = 0; i < framesPerBlock; i++)
				{
					if (readFrame >= frameCount)
					{
						if (!playback->loop)
						{
							block[i * 2 + 0] = 0;
							block[i * 2 + 1] = 0;
							endReached = true;
							continue;
						}
						readFrame = playback->loopFrame; // boot sounds loop from their loop point until the title takes over
					}
					float volume = 1.0f;
					if (fading)
					{
						volume = fadeOutFrame < fadeOutFrames ? powf(10.0f, ((float)fadeOutFrame / fadeOutFrames * -60.0f) / 20.0f) : 0.0f;
						fadeOutFrame++;
					}
					block[i * 2 + 0] = (sint16)(playback->samples[readFrame * 2 + 0] * volume);
					block[i * 2 + 1] = (sint16)(playback->samples[readFrame * 2 + 1] * volume);
					readFrame++;
				}
				playedFrames += framesPerBlock;
				device->FeedBlock(block.data());
				if ((fading && fadeOutFrame >= fadeOutFrames) || endReached)
					break;
			}
			if (fading && fadeOutFrame >= fadeOutFrames)
				break;
			std::this_thread::sleep_for(std::chrono::milliseconds(framesPerBlock * 1000 / sampleRate));
		}
		// let the queued blocks play out before closing the device
		if (!playback->stopRequested)
			std::this_thread::sleep_for(std::chrono::milliseconds(500));
		device->Stop();
		playback->finished = true;
	}

	// btsnd: u32be target (0 TV, 1 GamePad, 2 both), u32be loop point (in frames), then 48 kHz 16-bit stereo PCM (big endian)
	static bool _StartPlayback(const uint8* data, uint32 size, uint64 titleId)
	{
		if (size <= 8)
		{
			cemuLog_log(LogType::Force, "Transition audio: {} bytes is too small for a boot sound", size);
			return false;
		}
		uint32 target = _swapEndianU32(*(uint32*)(data + 0));
		uint32 loopFrame = _swapEndianU32(*(uint32*)(data + 4));
		size_t frameCount = (size - 8) / 4;
		if ((size - 8) % 4)
			cemuLog_log(LogType::Force, "Transition audio: PCM data is not a whole number of stereo frames, {} bytes ignored", (size - 8) % 4);
		if (frameCount == 0)
			return false;
		if (loopFrame >= frameCount)
		{
			cemuLog_log(LogType::Force, "Transition audio: loop point {} is past the end ({} frames), looping from the start", loopFrame, frameCount);
			loopFrame = 0;
		}
		cemuLog_log(LogType::Force, "Transition audio: playing {:.2f} s boot sound for {:016x} (target {}, loop point {})", (double)frameCount / 48000.0, titleId, target, loopFrame);
		auto playback = std::make_shared<TransitionAudioPlayback>();
		playback->loopFrame = loopFrame;
		playback->samples.resize(frameCount * 2);
		const uint16be* pcm = (const uint16be*)(data + 8);
		for (size_t i = 0; i < frameCount * 2; i++)
			playback->samples[i] = (sint16)(uint16)pcm[i];
		std::unique_lock _l(s_playbackMutex);
		if (s_playback)
			s_playback->stopRequested = true;
		s_playback = playback;
		std::thread(_PlaybackThread, playback).detach();
		return true;
	}

	void TransitionAudio_PlayBufferAsRawPCM(uint64 titleId)
	{
		if (s_audioSize == 0 || !s_buffer)
			return;
		uint32 size = std::min(s_audioSize, s_bufferCapacity);
		s_audioSize = 0;
		size_t frameCount = size / 4;
		if (frameCount == 0)
			return;
		cemuLog_log(LogType::Force, "Transition audio: playing {:.2f} s boot sound (raw PCM, once) for {:016x}", (double)frameCount / 48000.0, titleId);
		auto playback = std::make_shared<TransitionAudioPlayback>();
		playback->loop = false;
		playback->samples.resize(frameCount * 2);
		const uint16be* pcm = (const uint16be*)s_buffer.GetPtr();
		for (size_t i = 0; i < frameCount * 2; i++)
			playback->samples[i] = (sint16)(uint16)pcm[i];
		std::unique_lock _l(s_playbackMutex);
		if (s_playback)
			s_playback->stopRequested = true;
		s_playback = playback;
		std::thread(_PlaybackThread, playback).detach();
	}

	bool TransitionAudio_IsPlaying()
	{
		std::unique_lock _l(s_playbackMutex);
		return s_playback && !s_playback->finished;
	}

	void TransitionAudio_OnAXInit()
	{
		std::unique_lock _l(s_playbackMutex);
		// root's boot sound (played once) keeps playing while the Wii U Menu loads, like on the console
		if (s_playback && !s_playback->finished && !s_playback->fadeOutRequested && s_playback->loop)
		{
			cemuLog_log(LogType::Force, "Transition audio: the title started its audio, fading out");
			s_playback->fadeOutRequested = true;
		}
	}

	void TransitionAudio_OnFirstFrame()
	{
		std::unique_lock _l(s_playbackMutex);
		// root's boot sound fades once the master title shows its first frame. On the console the menu takes about as
		// long to load as the sound lasts; in Cemu it loads faster and the sound would play over the menu's music
		if (s_playback && !s_playback->finished && !s_playback->fadeOutRequested && !s_playback->loop)
		{
			cemuLog_log(LogType::Force, "Transition audio: the master title shows its first frame, fading out the boot sound");
			s_playback->fadeOutRequested = true;
		}
	}

	void TransitionAudio_OnTitleLaunch(uint64 titleId)
	{
		if (s_audioSize == 0 || !s_buffer)
			return;
		uint32 size = std::min(s_audioSize, s_bufferCapacity);
		s_audioSize = 0;
		_StartPlayback(s_buffer.GetPtr(), size, titleId);
	}

	void TransitionAudio_ResetForTitle()
	{
		// the previous title's system heap is gone (or suspended with it)
		s_buffer = nullptr;
		s_bufferCapacity = 0;
		s_audioSize = 0;
	}

	/* guest exports. Not documented: modeled on OSGetForegroundBucket(void** ptr, uint32* size) */

	bool __OSGetTransitionAudioBuffer(MEMPTR<void>* bufferOut, uint32be* sizeOut)
	{
		cemuLog_log(LogType::Force, "__OSGetTransitionAudioBuffer(0x{:08x}, 0x{:08x}) (LR 0x{:08x})", MEMPTR<void>(bufferOut).GetMPTR(), MEMPTR<void>(sizeOut).GetMPTR(), PPCInterpreter_getCurrentInstance()->spr.LR);
		if (!s_buffer)
		{
			for (uint32 size : { TRANSITION_AUDIO_BUFFER_SIZE, TRANSITION_AUDIO_BUFFER_SIZE_MIN })
			{
				s_buffer = (uint8*)OSAllocFromSystem(size, 0x40);
				if (s_buffer)
				{
					s_bufferCapacity = size;
					break;
				}
			}
			if (!s_buffer)
				cemuLog_log(LogType::Force, "__OSGetTransitionAudioBuffer: unable to allocate the buffer");
		}
		if (bufferOut)
			*bufferOut = s_buffer.GetPtr();
		if (sizeOut)
			*sizeOut = s_buffer ? s_bufferCapacity : 0;
		return (bool)s_buffer;
	}

	void __OSSetTransitionAudioSize(uint32 size)
	{
		cemuLog_log(LogType::Force, "__OSSetTransitionAudioSize(0x{:x}) (LR 0x{:08x})", size, PPCInterpreter_getCurrentInstance()->spr.LR);
		if (size > s_bufferCapacity)
		{
			cemuLog_log(LogType::Force, "__OSSetTransitionAudioSize: size is larger than the buffer (0x{:x}), clamped", s_bufferCapacity);
			size = s_bufferCapacity;
		}
		s_audioSize = size;
		if (size >= 16 && s_buffer)
		{
			const uint8* p = s_buffer.GetPtr();
			cemuLog_log(LogType::Force, "__OSSetTransitionAudioSize: data starts with {:02x} {:02x} {:02x} {:02x}  {:02x} {:02x} {:02x} {:02x}  {:02x} {:02x} {:02x} {:02x}", p[0], p[1], p[2], p[3], p[4], p[5], p[6], p[7], p[8], p[9], p[10], p[11]);
		}
	}

	uint32 __OSGetTransitionAudioSize()
	{
		return s_audioSize;
	}

	void InitializeTransitionAudio()
	{
		cafeExportRegister("coreinit", __OSGetTransitionAudioBuffer, LogType::Placeholder);
		cafeExportRegister("coreinit", __OSSetTransitionAudioSize, LogType::Placeholder);
		cafeExportRegister("coreinit", __OSGetTransitionAudioSize, LogType::Placeholder);
	}
}

// per-process state, saved/restored when the title is suspended (see Cafe/CafeProcessState.h)
namespace coreinit
{
	CAFE_PROCESS_STATE(s_buffer);
	CAFE_PROCESS_STATE(s_bufferCapacity);
	CAFE_PROCESS_STATE(s_audioSize);
}
