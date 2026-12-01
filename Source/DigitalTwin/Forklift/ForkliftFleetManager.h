#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "ForkliftFleetManager.generated.h"

class AAutomatedForklift;

/** Small local fleet coordinator for the factory simulation. */
UCLASS()
class DIGITALTWIN_API AForkliftFleetManager : public AActor
{
	GENERATED_BODY()

public:
	AForkliftFleetManager();
	virtual void Tick(float DeltaSeconds) override;

	void RegisterForklift(AAutomatedForklift* Forklift);
	void ToggleFleetOperation(AAutomatedForklift* RequestingForklift);
	void NotifyPlayerDeliveryOrder(AAutomatedForklift* RequestingForklift, int32 Zone, int32 Slot);
	void NotifyStationArrival(AAutomatedForklift* Forklift, int32 Zone, int32 Slot);
	int32 GetFleetSize() const { return PatrolForklifts.Num(); }

private:
	bool DeployFleet(AAutomatedForklift* LeadForklift);
	bool IsSpawnAreaClear(const FVector& Location, const AAutomatedForklift* IgnoreForklift) const;
	void UpdateDeadlockHandling(float DeltaSeconds);
	void TryStartPlayerDeliveryTasks();
	void UpdatePlayerDeliveryTasks(float DeltaSeconds);
	bool FindSlotDeck(int32 Zone, int32 Slot, FBox& OutDeck) const;
	bool IsRackSlotOccupied(int32 Zone, int32 Slot) const;
	void FailWorkerTask(int32 TaskIndex, const FString& Reason);
	struct FForkliftWorkTask;
	void ReleaseWorkerTaskSlots(const FForkliftWorkTask& Task);
	void CompleteWorkerTask(int32 TaskIndex);

	enum class EWorkerTaskPhase : uint8 { ToSource, WaitForPickupHeight, Picking, ToBuffer, Unloading };
	struct FForkliftWorkTask
	{
		TWeakObjectPtr<AAutomatedForklift> Forklift;
		int32 SourceZone = INDEX_NONE;
		int32 SourceSlot = INDEX_NONE;
		int32 BufferSlot = INDEX_NONE;
		EWorkerTaskPhase Phase = EWorkerTaskPhase::ToSource;
		bool bArrived = false;
		float PhaseStartSeconds = 0.f;
	};

	UPROPERTY() TArray<TObjectPtr<AAutomatedForklift>> AllForklifts;
	UPROPERTY() TArray<TObjectPtr<AAutomatedForklift>> PatrolForklifts;
	TMap<uint64, float> BlockedPairSeconds;
	TArray<FForkliftWorkTask> WorkTasks;
	TSet<int32> ReservedRackSlots;
	TSet<int32> FailedSourceSlots;
	TWeakObjectPtr<AAutomatedForklift> PlayerDeliveryForklift;
	FBox PlayerReservedApproach{ForceInit};
	int32 PlayerDeliverySlotCode = INDEX_NONE;
	bool bPlayerDeliveryOrderPending = false;
	float LastDispatchAttemptSeconds = -1.f;
	float DeadlockCheckElapsed = 0.f;
	float WorkDispatchElapsed = 0.f;
	bool bFleetMoving = false;
	int32 NextFleetId = 0;
	static constexpr int32 PatrolFleetSize = 3;
};
