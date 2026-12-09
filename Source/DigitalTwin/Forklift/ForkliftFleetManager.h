#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "ForkliftFleetManager.generated.h"

class AAutomatedForklift;
class APallet;

/** Small local fleet coordinator for the factory simulation. */
UCLASS()
class DIGITALTWIN_API AForkliftFleetManager : public AActor
{
	GENERATED_BODY()

public:
	AForkliftFleetManager();
	virtual void Tick(float DeltaSeconds) override;

	void RegisterForklift(AAutomatedForklift* Forklift);
	void InitializeParking(AAutomatedForklift* LeadForklift);
	bool GetParkingPosition(int32 FleetId, FVector& OutPosition) const;
	void ToggleFleetOperation(AAutomatedForklift* RequestingForklift);
	void NotifyPlayerDeliveryOrder(AAutomatedForklift* RequestingForklift, int32 Zone, int32 Slot);
	void NotifyStationArrival(AAutomatedForklift* Forklift, int32 Zone, int32 Slot);
	int32 GetFleetSize() const { return PatrolForklifts.Num(); }
	bool SetTotalVehicleCount(AAutomatedForklift* LeadForklift, int32 Total, FString& Error);

private:
	bool DeployFleet(AAutomatedForklift* LeadForklift, int32 TargetWorkers = 2);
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
	bool PrepareStagingOperation(AAutomatedForklift* LeadForklift);
	void UpdateStagingOperation();
	void StartNextStagingWorker();
	void MarkStagingArea(const FBox2D& Bounds);
	enum class EStagingPhase : uint8 { Idle, ToOuterApproach, ToPickupApproach, Picking, ToDestination, Unloading };
	struct FStagingOrder
	{
		TWeakObjectPtr<APallet> Pallet;
		int32 Zone = INDEX_NONE;
		int32 Slot = INDEX_NONE;
	};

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
	TArray<FStagingOrder> StagingOrders;
	TWeakObjectPtr<AAutomatedForklift> StagingLeadForklift;
	int32 StagingWorkerIndex = INDEX_NONE;
	EStagingPhase StagingPhase = EStagingPhase::Idle;
	float StagingPhaseStartSeconds = 0.f;
	float StagingPreparationStartSeconds = 0.f;
	float NextStagingRouteAttemptSeconds = 0.f;
	float NextStagingStatusSeconds = 0.f;
	int32 StagingCompletedCount = 0;
	bool bStagingRouteIssued = false;
	bool bStagingArrived = false;
	bool bStagingOperationActive = false;
	bool bStagingPreparationPending = false;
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
	int32 ConfiguredWorkerCount = 2;
	TWeakObjectPtr<AAutomatedForklift> ParkingLead;
	TMap<int32, FVector> ParkingPositions;
	bool bParkingDeploymentPending = false;
	float NextParkingAttemptSeconds = 0.f;
};
