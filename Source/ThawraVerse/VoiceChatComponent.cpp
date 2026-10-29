#include "VoiceChatComponent.h"
#include "VoiceModule.h"
#include "HttpModule.h"
#include "Interfaces/IHttpResponse.h"
#include "Dom/JsonObject.h"
#include "Serialization/JsonSerializer.h"
#include "Misc/Base64.h"
#include "Sound/SoundWaveProcedural.h"
#include "Components/AudioComponent.h"
#include "Kismet/GameplayStatics.h"

UVoiceChatComponent::UVoiceChatComponent()
{
	PrimaryComponentTick.bCanEverTick = true;
	PrimaryComponentTick.bStartWithTickEnabled = false; // يعمل فقط أثناء التسجيل
}

void UVoiceChatComponent::SetState(EVoiceChatState NewState)
{
	if (State == NewState) return;
	State = NewState;
	OnStateChanged.Broadcast(State);
}

void UVoiceChatComponent::Fail(const FString& Message)
{
	UE_LOG(LogTemp, Warning, TEXT("VoiceChat: %s"), *Message);
	StopCapture();
	OnError.Broadcast(Message);
	SetState(EVoiceChatState::Idle);
}

// ---------------------------------------------------------------- Recording

void UVoiceChatComponent::StartRecording()
{
	UE_LOG(LogTemp, Warning, TEXT("VoiceChat: StartRecording called (state=%d)"), (int32)State);
	if (State == EVoiceChatState::Recording) return;
	Cancel(); // يقطع كلام الشخصية أو طلبًا معلقًا (مقاطعة)

	Pcm.Reset();
	Capture = FVoiceModule::Get().CreateVoiceCapture(TEXT(""), CaptureRate, 1);
	if (!Capture.IsValid() || !Capture->Start())
	{
		Capture.Reset();
		Fail(TEXT("تعذر تشغيل الميكروفون. تأكد من [Voice] bEnabled=true في DefaultEngine.ini ومن إذن الميكروفون."));
		return;
	}
	SetComponentTickEnabled(true);
	SetState(EVoiceChatState::Recording);
	UE_LOG(LogTemp, Warning, TEXT("VoiceChat: mic capture started"));
}

void UVoiceChatComponent::DrainCapture()
{
	if (!Capture.IsValid()) return;
	uint32 Available = 0;
	if (Capture->GetCaptureState(Available) == EVoiceCaptureState::Ok && Available > 0)
	{
		const int32 Old = Pcm.Num();
		Pcm.AddUninitialized(Available);
		uint32 Read = 0;
		Capture->GetVoiceData(Pcm.GetData() + Old, Available, Read);
		Pcm.SetNum(Old + Read, EAllowShrinking::No);
	}
}

void UVoiceChatComponent::StopCapture()
{
	if (Capture.IsValid())
	{
		Capture->Stop();
		Capture.Reset();
	}
	SetComponentTickEnabled(false);
}

void UVoiceChatComponent::TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction)
{
	Super::TickComponent(DeltaTime, TickType, ThisTickFunction);
	if (State != EVoiceChatState::Recording) return;

	DrainCapture();
	const float Seconds = (float)Pcm.Num() / (CaptureRate * 2);
	if (Seconds >= MaxRecordSeconds)
	{
		StopRecordingAndSend();
	}
}

void UVoiceChatComponent::StopRecordingAndSend()
{
	UE_LOG(LogTemp, Warning, TEXT("VoiceChat: StopRecordingAndSend called (state=%d)"), (int32)State);
	if (State != EVoiceChatState::Recording) return;

	DrainCapture();
	StopCapture();

	const float Seconds = (float)Pcm.Num() / (CaptureRate * 2);
	UE_LOG(LogTemp, Warning, TEXT("VoiceChat: captured %d bytes (%.2f s)"), Pcm.Num(), Seconds);
	if (Seconds < MinRecordSeconds)
	{
		UE_LOG(LogTemp, Warning, TEXT("VoiceChat: recording too short or empty, not sent"));
		SetState(EVoiceChatState::Idle);
		return;
	}

	TSharedRef<IHttpRequest, ESPMode::ThreadSafe> Req = FHttpModule::Get().CreateRequest();
	Req->SetURL(ServerUrl);
	Req->SetVerb(TEXT("POST"));
	Req->SetHeader(TEXT("Content-Type"), TEXT("audio/wav"));
	Req->SetHeader(TEXT("X-Npc-Id"), NpcId);
	Req->SetHeader(TEXT("X-Session-Id"), SessionId);
	if (!ApiKey.IsEmpty()) Req->SetHeader(TEXT("x-api-key"), ApiKey);
	Req->SetTimeout(RequestTimeoutSeconds);
	Req->SetContent(MakeWav(Pcm, CaptureRate));
	Req->OnProcessRequestComplete().BindUObject(this, &UVoiceChatComponent::OnHttpDone);
	PendingRequest = Req;
	Pcm.Reset();

	SetState(EVoiceChatState::Thinking);
	UE_LOG(LogTemp, Warning, TEXT("VoiceChat: sending to %s"), *ServerUrl);
	Req->ProcessRequest();
}

void UVoiceChatComponent::Cancel()
{
	StopCapture();
	if (PendingRequest.IsValid())
	{
		PendingRequest->OnProcessRequestComplete().Unbind();
		PendingRequest->CancelRequest();
		PendingRequest.Reset();
	}
	if (ReplyAudio)
	{
		ReplyAudio->OnAudioFinished.RemoveAll(this);
		ReplyAudio->Stop();
		ReplyAudio = nullptr;
	}
	ReplyWave = nullptr;
	Pcm.Reset();
	SetState(EVoiceChatState::Idle);
}

void UVoiceChatComponent::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	Cancel();
	Super::EndPlay(EndPlayReason);
}

// ---------------------------------------------------------------- Server reply

void UVoiceChatComponent::OnHttpDone(FHttpRequestPtr Req, FHttpResponsePtr Res, bool bOk)
{
	PendingRequest.Reset();
	UE_LOG(LogTemp, Warning, TEXT("VoiceChat: reply received ok=%d code=%d"), bOk ? 1 : 0, Res.IsValid() ? Res->GetResponseCode() : -1);

	if (!bOk || !Res.IsValid())
	{
		Fail(FString::Printf(TEXT("لا يوجد رد من السيرفر (%s)"), *ServerUrl));
		return;
	}
	if (Res->GetResponseCode() != 200)
	{
		Fail(FString::Printf(TEXT("السيرفر أعاد الكود %d"), Res->GetResponseCode()));
		return;
	}

	TSharedPtr<FJsonObject> Json;
	const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(Res->GetContentAsString());
	if (!FJsonSerializer::Deserialize(Reader, Json) || !Json.IsValid())
	{
		Fail(TEXT("رد السيرفر ليس JSON صالحًا"));
		return;
	}

	FString Text;
	if (Json->TryGetStringField(TEXT("text"), Text))
	{
		OnReplyText.Broadcast(Text);
	}

	FString B64;
	TArray<uint8> Wav;
	if (Json->TryGetStringField(TEXT("audio_base64"), B64) && !B64.IsEmpty() && FBase64::Decode(B64, Wav))
	{
		PlayReplyWav(Wav);
	}
	else
	{
		SetState(EVoiceChatState::Idle); // رد نصي فقط
	}
}

void UVoiceChatComponent::PlayReplyWav(const TArray<uint8>& Wav)
{
	int32 Rate, Channels, Offset, Size;
	if (!ParseWav(Wav, Rate, Channels, Offset, Size))
	{
		Fail(TEXT("صوت الرد ليس WAV بصيغة PCM16"));
		return;
	}

	ReplyWave = NewObject<USoundWaveProcedural>(this);
	ReplyWave->SetSampleRate(Rate);
	ReplyWave->NumChannels = Channels;
	ReplyWave->Duration = (float)(Size / 2 / Channels) / (float)Rate;
	ReplyWave->SoundGroup = SOUNDGROUP_Voice;
	ReplyWave->bLooping = false;
	ReplyWave->QueueAudio(Wav.GetData() + Offset, Size);

	USceneComponent* Root = GetOwner() ? GetOwner()->GetRootComponent() : nullptr;
	ReplyAudio = UGameplayStatics::SpawnSoundAttached(
		ReplyWave, Root, NAME_None, FVector::ZeroVector, EAttachLocation::KeepRelativeOffset,
		false, 1.f, 1.f, 0.f, AttenuationSettings, nullptr, true);

	if (!ReplyAudio)
	{
		Fail(TEXT("تعذر تشغيل صوت الرد"));
		return;
	}
	ReplyAudio->OnAudioFinished.AddDynamic(this, &UVoiceChatComponent::HandleAudioFinished);
	SetState(EVoiceChatState::Speaking);
}

void UVoiceChatComponent::HandleAudioFinished()
{
	ReplyAudio = nullptr;
	ReplyWave = nullptr;
	if (State == EVoiceChatState::Speaking)
	{
		SetState(EVoiceChatState::Idle);
	}
}

// ---------------------------------------------------------------- WAV helpers

TArray<uint8> UVoiceChatComponent::MakeWav(const TArray<uint8>& Pcm16, int32 Rate)
{
	TArray<uint8> Out;
	Out.Reserve(44 + Pcm16.Num());
	auto W32 = [&Out](uint32 V) { Out.Append(reinterpret_cast<const uint8*>(&V), 4); };
	auto W16 = [&Out](uint16 V) { Out.Append(reinterpret_cast<const uint8*>(&V), 2); };
	Out.Append(reinterpret_cast<const uint8*>("RIFF"), 4); W32(36 + Pcm16.Num());
	Out.Append(reinterpret_cast<const uint8*>("WAVE"), 4);
	Out.Append(reinterpret_cast<const uint8*>("fmt "), 4); W32(16);
	W16(1); W16(1); W32(Rate); W32(Rate * 2); W16(2); W16(16);
	Out.Append(reinterpret_cast<const uint8*>("data"), 4); W32(Pcm16.Num());
	Out.Append(Pcm16);
	return Out;
}

bool UVoiceChatComponent::ParseWav(const TArray<uint8>& Wav, int32& Rate, int32& Channels, int32& DataOffset, int32& DataSize)
{
	if (Wav.Num() < 44 || FMemory::Memcmp(Wav.GetData(), "RIFF", 4) != 0 || FMemory::Memcmp(Wav.GetData() + 8, "WAVE", 4) != 0)
		return false;

	auto R32 = [&Wav](int32 O) { uint32 V; FMemory::Memcpy(&V, Wav.GetData() + O, 4); return V; };
	auto R16 = [&Wav](int32 O) { uint16 V; FMemory::Memcpy(&V, Wav.GetData() + O, 2); return V; };

	bool bFmt = false;
	int32 Pos = 12;
	while (Pos + 8 <= Wav.Num())
	{
		const int32 ChunkSize = (int32)R32(Pos + 4);
		if (FMemory::Memcmp(Wav.GetData() + Pos, "fmt ", 4) == 0 && Pos + 8 + 16 <= Wav.Num())
		{
			if (R16(Pos + 8) != 1 || R16(Pos + 22) != 16) return false; // PCM16 فقط
			Channels = R16(Pos + 10);
			Rate = (int32)R32(Pos + 12);
			bFmt = true;
		}
		else if (FMemory::Memcmp(Wav.GetData() + Pos, "data", 4) == 0)
		{
			if (!bFmt || Channels < 1) return false;
			DataOffset = Pos + 8;
			DataSize = FMath::Min(ChunkSize, Wav.Num() - DataOffset);
			DataSize -= DataSize % (2 * Channels);
			return DataSize > 0;
		}
		Pos += 8 + ChunkSize + (ChunkSize & 1);
	}
	return false;
}
