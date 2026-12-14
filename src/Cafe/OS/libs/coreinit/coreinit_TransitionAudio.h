#pragma once

// Transition audio: the Wii U Menu copies the next title's boot sound (meta/bootSound.btsnd) into a buffer it gets
// from __OSGetTransitionAudioBuffer, sets its size with __OSSetTransitionAudioSize and launches the title. The system
// then plays it while the new title loads. Cemu plays it on the host, from the launch until the new title starts its
// own audio (AXInit)
namespace coreinit
{
	void InitializeTransitionAudio(); // registers the exports
	void TransitionAudio_ResetForTitle(); // per title start: the buffer lived in the previous title's system heap
	void TransitionAudio_OnTitleLaunch(uint64 titleId); // a title switch was requested: start playing the buffer, if filled
	void TransitionAudio_PlayBufferAsRawPCM(uint64 titleId); // root's boot sound: the buffer holds PCM without a header, played once
	void TransitionAudio_OnAXInit(); // the new title started its audio: fade out
	void TransitionAudio_OnFirstFrame(); // a title other than root sent its first frame to the screen: fade out root's boot sound
	bool TransitionAudio_IsPlaying();
}
