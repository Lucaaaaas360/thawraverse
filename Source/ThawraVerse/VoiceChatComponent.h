#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "Interfaces/IHttpRequest.h"
#include "Interfaces/VoiceCapture.h"
#include "VoiceChatComponent.generated.h"

class USoundWaveProcedural;
class UAudioComponent;
class USoundAttenuation;

UENUM(BlueprintType)
enum class EVoiceChatState : uint8
{
	Idle,       // جاهز
	Recording,  // اللاعب يتكلم
	Thinking,   // بانتظار رد السيرفر
	Speaking    // الشخصية تتكلم
};

DECLARE_DYNAMIC_MULTICAST_DELEGATE_OneParam(FOnVoiceChatState, EVoiceChatState, NewState);
DECLARE_DYNAMIC_MULTICAST_DELEGATE_OneParam(FOnVoiceReplyText, const FString&, Text);
DECLARE_DYNAMIC_MULTICAST_DELEGATE_OneParam(FOnVoiceChatError, const FString&, Message);

/** ضعه على شخصية الـ NPC. سجّل صوت اللاعب، أرسله للسيرفر، شغّل الرد. */
UCLASS(ClassGroup=(Custom), meta=(BlueprintSpawnableComponent))
class THAWRAVERSE_API UVoiceChatComponent : public UActorComponent
{
	GENERATED_BODY()

public:
	UVoiceChatComponent();

	/** عنوان السيرفر المحلي */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="VoiceChat")
	FString ServerUrl = TEXT("http://127.0.0.1:8000/ask_ammar");

	/** يطابق GAME_API_KEY في ملف .env للسيرفر (header اسمه x-api-key). اتركه فارغًا إن لم تفعّل الحماية */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="VoiceChat")
	FString ApiKey;

	/** معرّف الشخصية: يرسله كـ header اسمه X-Npc-Id ليختار السيرفر الشخصية */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="VoiceChat")
	FString NpcId = TEXT("3amar");

	/** معرّف المحادثة (X-Session-Id) لذاكرة المحادثة على السيرفر */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="VoiceChat")
	FString SessionId = TEXT("player0");

	/** أقصى مدة تسجيل بالثواني، ثم يرسل تلقائيًا */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="VoiceChat")
	float MaxRecordSeconds = 20.f;

	/** أقل مدة تسجيل تُرسل (لتجاهل الضغطات العرضية) */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="VoiceChat")
	float MinRecordSeconds = 0.5f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="VoiceChat")
	float RequestTimeoutSeconds = 90.f;

	/** اختياري: للصوت المكاني (3D). إن تُرك فارغًا يُشغَّل الصوت غير مكاني */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="VoiceChat")
	TObjectPtr<USoundAttenuation> AttenuationSettings;

	UPROPERTY(BlueprintAssignable, Category="VoiceChat")
	FOnVoiceChatState OnStateChanged;

	/** نص رد الشخصية (للترجمة/الـ Widget فوق رأسها) */
	UPROPERTY(BlueprintAssignable, Category="VoiceChat")
	FOnVoiceReplyText OnReplyText;

	UPROPERTY(BlueprintAssignable, Category="VoiceChat")
	FOnVoiceChatError OnError;

	UFUNCTION(BlueprintCallable, Category="VoiceChat")
	void StartRecording();

	UFUNCTION(BlueprintCallable, Category="VoiceChat")
	void StopRecordingAndSend();

	/** إلغاء التسجيل/الطلب/الصوت الحالي */
	UFUNCTION(BlueprintCallable, Category="VoiceChat")
	void Cancel();

	UFUNCTION(BlueprintPure, Category="VoiceChat")
	EVoiceChatState GetState() const { return State; }

	virtual void TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction) override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;

private:
	static constexpr int32 CaptureRate = 16000;

	EVoiceChatState State = EVoiceChatState::Idle;
	TSharedPtr<IVoiceCapture> Capture;
	TArray<uint8> Pcm;
	TSharedPtr<IHttpRequest, ESPMode::ThreadSafe> PendingRequest;

	UPROPERTY(Transient) TObjectPtr<USoundWaveProcedural> ReplyWave;
	UPROPERTY(Transient) TObjectPtr<UAudioComponent> ReplyAudio;

	void SetState(EVoiceChatState NewState);
	void DrainCapture();
	void StopCapture();
	void Fail(const FString& Message);

	void OnHttpDone(FHttpRequestPtr Req, FHttpResponsePtr Res, bool bOk);
	void PlayReplyWav(const TArray<uint8>& Wav);

	UFUNCTION() void HandleAudioFinished();

	static TArray<uint8> MakeWav(const TArray<uint8>& Pcm16, int32 Rate);
	static bool ParseWav(const TArray<uint8>& Wav, int32& Rate, int32& Channels, int32& DataOffset, int32& DataSize);
};
