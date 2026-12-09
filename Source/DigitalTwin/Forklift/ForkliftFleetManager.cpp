#include "Forklift/ForkliftFleetManager.h"

#include "Forklift/AutomatedForklift.h"
#include "Forklift/Pallet.h"
#include "Forklift/WoodPallet.h"
#include "Components/BoxComponent.h"
#include "Components/PrimitiveComponent.h"
#include "Engine/World.h"
#include "Engine/OverlapResult.h"
#include "Engine/EngineTypes.h"
#include "EngineUtils.h"
#include "Engine/StaticMeshActor.h"
#include "Components/StaticMeshComponent.h"
#include "Components/TextRenderComponent.h"
#include "DrawDebugHelpers.h"

AForkliftFleetManager::AForkliftFleetManager()
{
	PrimaryActorTick.bCanEverTick = true;
	PrimaryActorTick.TickInterval = .5f;
}

void AForkliftFleetManager::RegisterForklift(AAutomatedForklift* Forklift)
{
	if (!IsValid(Forklift) || AllForklifts.Contains(Forklift)) return;
	AllForklifts.Add(Forklift);
	Forklift->SetFleetIdentity(NextFleetId++, this);
}

void AForkliftFleetManager::InitializeParking(AAutomatedForklift* LeadForklift)
{
	ParkingLead = LeadForklift;
	bParkingDeploymentPending = IsValid(LeadForklift) && GetWorld() && GetWorld()->GetMapName().Contains(TEXT("Factory"));
	NextParkingAttemptSeconds = 0.f;
	if (!bParkingDeploymentPending) return;
	ParkingPositions.Add(0, LeadForklift->GetActorLocation());
	// Initial placement only: reserve three clear footprints along the wall
	// opposite inbound, before any vehicle starts a job.
	for (TActorIterator<AStaticMeshActor> It(GetWorld()); It; ++It)
	{
		if (!It->GetActorNameOrLabel().StartsWith(TEXT("Factory_Floor"))) continue;
		const FBox Floor = It->GetComponentsBoundingBox();
		if (!Floor.IsValid || Floor.GetSize().X < 2500.f || Floor.GetSize().Y < 2000.f) break;
		const float Y = Floor.Max.Y - 500.f;
		for (float X = Floor.Min.X + 500.f; X + 1500.f <= Floor.Max.X - 500.f; X += 300.f)
		{
			const FVector A(X, Y, LeadForklift->GetActorLocation().Z);
			const FVector B(X + 750.f, Y, A.Z), C(X + 1500.f, Y, A.Z);
			if (!IsSpawnAreaClear(A, LeadForklift) || !IsSpawnAreaClear(B, LeadForklift) || !IsSpawnAreaClear(C, LeadForklift)) continue;
			LeadForklift->SetActorLocationAndRotation(A, FRotator(0.f, -90.f, 0.f), false, nullptr, ETeleportType::TeleportPhysics);
			ParkingPositions.Add(0, A); ParkingPositions.Add(1, B); ParkingPositions.Add(2, C);
			UE_LOG(LogTemp, Display, TEXT("[FORKLIFT_FLEET] reserved three parking positions facing inbound"));
			return;
		}
		break;
	}
	UE_LOG(LogTemp, Warning, TEXT("[FORKLIFT_FLEET] no clear three-vehicle parking row; retaining existing lead position"));
}

bool AForkliftFleetManager::GetParkingPosition(int32 FleetId, FVector& OutPosition) const
{
	if (const FVector* Position = ParkingPositions.Find(FleetId)) { OutPosition = *Position; return true; }
	return false;
}

bool AForkliftFleetManager::IsSpawnAreaClear(const FVector& Location, const AAutomatedForklift* IgnoreForklift) const
{
	if (!GetWorld()) return false;
	FCollisionObjectQueryParams ObjectTypes;
	ObjectTypes.AddObjectTypesToQuery(ECC_WorldStatic);
	ObjectTypes.AddObjectTypesToQuery(ECC_WorldDynamic);
	ObjectTypes.AddObjectTypesToQuery(ECC_PhysicsBody);
	ObjectTypes.AddObjectTypesToQuery(ECC_Pawn);
	FCollisionQueryParams Query(SCENE_QUERY_STAT(ForkliftFleetSpawn), false, IgnoreForklift);
	FHitResult Floor;
	if (!GetWorld()->LineTraceSingleByObjectType(Floor, Location + FVector(0.f, 0.f, 20.f),
		Location - FVector(0.f, 0.f, 120.f), ObjectTypes, Query) ||
		Floor.ImpactNormal.Z < .9f ||
		(IgnoreForklift && FMath::Abs(Floor.ImpactPoint.Z -
			(IgnoreForklift->GetActorLocation().Z - IgnoreForklift->BodyCollision->GetScaledBoxExtent().Z)) > 15.f))
		return false;
	TArray<FOverlapResult> Overlaps;
	// The body/tines extend forward from the actor origin. Keep the query above
	// the floor; an earlier 100 cm half-height intersected the floor and rejected
	// every candidate as occupied.
	const FVector QueryLocation = Location + FVector(0.f, 0.f, 8.f);
	const FCollisionShape Footprint = FCollisionShape::MakeBox(FVector(275.f, 105.f, 42.f));
	if (!GetWorld()->OverlapMultiByObjectType(Overlaps, QueryLocation, FRotator(0.f, -90.f, 0.f).Quaternion(), ObjectTypes, Footprint, Query)) return true;
	for (const FOverlapResult& Overlap : Overlaps)
	{
		const AActor* Other = Overlap.GetActor();
		if (Other && Other != IgnoreForklift && !Other->IsA<AForkliftFleetManager>()) return false;
	}
	return true;
}

bool AForkliftFleetManager::DeployFleet(AAutomatedForklift* LeadForklift, int32 TargetWorkers)
{
	TargetWorkers = FMath::Clamp(TargetWorkers, 0, 2);
	if (!GetWorld() || !IsValid(LeadForklift)) return false;
	if (PatrolForklifts.Num() >= TargetWorkers) return true;
	const int32 Missing = TargetWorkers - PatrolForklifts.Num();
	const FVector Origin = LeadForklift->GetActorLocation();
	const FRotator Rotation(0.f, -90.f, 0.f);
	TArray<FVector> SpawnLocations;
	if (PatrolForklifts.IsEmpty() && Missing == 2 && ParkingPositions.Contains(1) && ParkingPositions.Contains(2) &&
		IsSpawnAreaClear(ParkingPositions[1], LeadForklift) && IsSpawnAreaClear(ParkingPositions[2], LeadForklift))
	{
		SpawnLocations.Add(ParkingPositions[1]); SpawnLocations.Add(ParkingPositions[2]);
	}
	FBox FactoryFloor(ForceInit);
	for (TActorIterator<AStaticMeshActor> It(GetWorld()); It; ++It)
		if (It->GetActorNameOrLabel().StartsWith(TEXT("Factory_Floor"))) { FactoryFloor = It->GetComponentsBoundingBox(); break; }
	if (SpawnLocations.IsEmpty() && FactoryFloor.IsValid && FactoryFloor.GetSize().X > 2000.f && FactoryFloor.GetSize().Y > 2000.f)
	{
		// Search pairs along one perimeter edge, inset from the wall. Test the
		// complete footprint and floor before creating either vehicle.
		const float Inset = 500.f, Spacing = 750.f;
		for (const int32 Edge : {1, 2, 3})
		{
			if (!SpawnLocations.IsEmpty()) break;
			const bool bAlongX = Edge < 2;
			const float Min = (bAlongX ? FactoryFloor.Min.X : FactoryFloor.Min.Y) + Inset;
			const float Max = (bAlongX ? FactoryFloor.Max.X : FactoryFloor.Max.Y) - Inset;
			const float Fixed = Edge == 0 ? FactoryFloor.Min.Y + Inset : Edge == 1 ? FactoryFloor.Max.Y - Inset : Edge == 2 ? FactoryFloor.Min.X + Inset : FactoryFloor.Max.X - Inset;
			for (float Along = Min; Along + Spacing <= Max && SpawnLocations.IsEmpty(); Along += 300.f)
			{
				const FVector A(bAlongX ? Along : Fixed, bAlongX ? Fixed : Along, Origin.Z);
				const FVector B(bAlongX ? Along + Spacing : Fixed, bAlongX ? Fixed : Along + Spacing, Origin.Z);
				// Inbound is on the Min.Y side of Factory; keep parking on the
				// opposite half instead of overlapping marked inbound bays.
				if (A.Y < FactoryFloor.GetCenter().Y || B.Y < FactoryFloor.GetCenter().Y) continue;
				if (FVector::Dist2D(A, Origin) < 700.f || FVector::Dist2D(B, Origin) < 700.f ||
					!IsSpawnAreaClear(A, LeadForklift) || (Missing > 1 && !IsSpawnAreaClear(B, LeadForklift))) continue;
				SpawnLocations.Add(A); if (Missing > 1) SpawnLocations.Add(B);
			}
		}
	}
	const FVector Right = LeadForklift->GetActorRightVector();
	const FVector Forward = LeadForklift->GetActorForwardVector();
	const float CandidateRadii[] = {1600.f, 2000.f, 2400.f, 3000.f, 3700.f, 4500.f, 5400.f, 6400.f};
	for (const float Radius : CandidateRadii)
	{
		if (FactoryFloor.IsValid) break;
		if (SpawnLocations.Num() >= Missing) break;
		for (int32 Direction = 0; Direction < 16 && SpawnLocations.Num() < Missing; ++Direction)
		{
			const float Angle = 2.f * UE_PI * static_cast<float>(Direction) / 16.f;
			const FVector Offset = (Right * FMath::Cos(Angle) + Forward * FMath::Sin(Angle)) * Radius;
			const FVector Candidate = Origin + Offset;
			if (!IsSpawnAreaClear(Candidate, LeadForklift)) continue;
			bool bSeparatedFromPlanned = true;
			for (const FVector& Planned : SpawnLocations)
			{
				if (FVector::DistSquared2D(Candidate, Planned) < FMath::Square(1400.f))
				{
					bSeparatedFromPlanned = false;
					break;
				}
			}
			if (bSeparatedFromPlanned) SpawnLocations.Add(Candidate);
		}
		if (SpawnLocations.Num() >= Missing) break;
	}
	if (SpawnLocations.Num() != Missing)
	{
		UE_LOG(LogTemp, Error, TEXT("[FORKLIFT_FLEET] Could not find the requested clear patrol spawn locations; found %d. Player forklift was left unchanged."), SpawnLocations.Num());
		return false;
	}

	TArray<AAutomatedForklift*> Spawned;
	for (const FVector& Candidate : SpawnLocations)
	{
		FActorSpawnParameters SpawnParams;
		// Candidate boxes above have already passed a conservative world overlap
		// query. Let UE resolve tiny contact-at-floor tolerances during spawn.
		SpawnParams.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AdjustIfPossibleButAlwaysSpawn;
		AAutomatedForklift* NewForklift = GetWorld()->SpawnActor<AAutomatedForklift>(
			AAutomatedForklift::StaticClass(), Candidate, Rotation, SpawnParams);
		if (!IsValid(NewForklift))
		{
			for (AAutomatedForklift* Partial : Spawned) if (IsValid(Partial)) Partial->Destroy();
			UE_LOG(LogTemp, Error, TEXT("[FORKLIFT_FLEET] A planned patrol spawn collided; removed partial deployment."));
			return false;
		}
		RegisterForklift(NewForklift);
		ParkingPositions.Add(NewForklift->GetFleetId(), NewForklift->GetActorLocation());
		PatrolForklifts.Add(NewForklift);
		Spawned.Add(NewForklift);
		const FVector Mark = Candidate - FVector(0.f, 0.f, LeadForklift->BodyCollision->GetScaledBoxExtent().Z - 3.f);
		DrawDebugBox(GetWorld(), Mark, FVector(300.f, 130.f, 1.f), LeadForklift->GetActorQuat(), FColor::Cyan, true, -1.f, 0, 4.f);
		DrawDebugString(GetWorld(), Mark + FVector(0.f, 0.f, 15.f), FString::Printf(TEXT("F-%02d STANDBY"), NewForklift->GetFleetId() + 1), nullptr, FColor::Cyan, -1.f, false);
	}
	UE_LOG(LogTemp, Display, TEXT("[FORKLIFT_FLEET] Deployed exactly %d separate patrol forklifts; player forklift remains untouched."), Spawned.Num());
	return Spawned.Num() == Missing;
}

bool AForkliftFleetManager::SetTotalVehicleCount(AAutomatedForklift* LeadForklift, int32 Total, FString& Error)
{
	if (!IsValid(LeadForklift) || Total < 1 || Total > 3) { Error = TEXT("전체 차량 수는 1~3대입니다"); return false; }
	if (bStagingOperationActive || bStagingPreparationPending || bPlayerDeliveryOrderPending || !WorkTasks.IsEmpty())
	{ Error = TEXT("편대 작업 중에는 차량 수를 변경할 수 없습니다"); return false; }
	RegisterForklift(LeadForklift);
	const int32 Workers = Total - 1;
	if (Workers > PatrolForklifts.Num())
	{
		if (!DeployFleet(LeadForklift, Workers)) { Error = TEXT("추가 차량을 배치할 빈 공간이 없습니다"); return false; }
	}
	else if (Workers < PatrolForklifts.Num())
	{
		for (int32 Index = PatrolForklifts.Num() - 1; Index >= Workers; --Index)
		{
			AAutomatedForklift* Worker = PatrolForklifts[Index];
			const EAutoPickupState Pickup = IsValid(Worker) ? Worker->GetAutoPickupState() : EAutoPickupState::Idle;
			if (IsValid(Worker) && (Worker->HasSupportedPallet() || Worker->IsNavigationActive() ||
				(Pickup != EAutoPickupState::Idle && Pickup != EAutoPickupState::Complete && Pickup != EAutoPickupState::Stopped && Pickup != EAutoPickupState::Failed)))
			{ Error = TEXT("제거할 차량이 운반 또는 주행 중입니다. 정지 후 다시 시도하세요"); return false; }
		}
		for (int32 Index = PatrolForklifts.Num() - 1; Index >= Workers; --Index)
		{
			AAutomatedForklift* Worker = PatrolForklifts[Index];
			PatrolForklifts.RemoveAt(Index);
			AllForklifts.Remove(Worker);
			if (IsValid(Worker)) { Worker->StopFleetWork(); Worker->Destroy(); }
		}
		NextFleetId = Total;
	}
	ConfiguredWorkerCount = Workers;
	bParkingDeploymentPending = false;
	Error = FString::Printf(TEXT("전체 차량 %d대 배치 완료"), Total);
	LeadForklift->SetFleetOperationMessage(Error);
	return true;
}

void AForkliftFleetManager::ToggleFleetOperation(AAutomatedForklift* RequestingForklift)
{
	if (!IsValid(RequestingForklift)) return;
	if (bStagingOperationActive || bStagingPreparationPending)
	{
		RequestingForklift->SetFleetOperationMessage(TEXT("팔레트 순차 배송 작업 중입니다"));
		return;
	}
	if (bPlayerDeliveryOrderPending || !WorkTasks.IsEmpty())
	{
		RequestingForklift->SetFleetOperationMessage(TEXT("팔레트 작업 중에는 순찰 모드를 바꿀 수 없습니다"));
		return;
	}
	RegisterForklift(RequestingForklift);
	if (ConfiguredWorkerCount == 0)
	{
		RequestingForklift->SetFleetOperationMessage(TEXT("모니터에서 전체 차량 1대로 설정됨"));
		return;
	}
	if (PatrolForklifts.Num() < ConfiguredWorkerCount && !DeployFleet(RequestingForklift, ConfiguredWorkerCount))
	{
		RequestingForklift->SetFleetOperationMessage(TEXT("순찰 지게차 3대를 배치할 공간을 찾지 못했습니다"));
		return;
	}

	StagingLeadForklift = RequestingForklift;
	if (ConfiguredWorkerCount < PatrolFleetSize)
	{
		for (AAutomatedForklift* Worker : PatrolForklifts)
			if (IsValid(Worker) && !Worker->IsNavigationActive()) Worker->ToggleNavigation();
		bFleetMoving = true;
		RequestingForklift->SetFleetOperationMessage(FString::Printf(TEXT("편대 %d대 순찰 중"), ConfiguredWorkerCount));
		return;
	}
	if (!PrepareStagingOperation(RequestingForklift))
	{
		// The current one-floor Factory keeps stock on racks and has no three
		// loose staging pallets. Deploy the workers visibly for independent patrol;
		// a later Y press can retry staged delivery when supplies exist.
		for (AAutomatedForklift* Worker : PatrolForklifts)
			if (IsValid(Worker) && !Worker->IsNavigationActive()) Worker->ToggleNavigation();
		bFleetMoving = true;
		RequestingForklift->SetFleetOperationMessage(TEXT("편대 3대 배치 · 공급 팔레트 없음: 독립 순찰 중"));
		return;
	}
	bFleetMoving = true;
	StartNextStagingWorker();
	UE_LOG(LogTemp, Display, TEXT("[FORKLIFT_FLEET] Three forklifts assigned sequential pallet delivery from the staging area."));
}

void AForkliftFleetManager::MarkStagingArea(const FBox2D& Bounds)
{
	UStaticMesh* Cube = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cube.Cube"));
	UMaterialInterface* Yellow = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/DigitalTwin/FactoryAssets/M_Yellow.M_Yellow"));
	if (!Cube) return;
	const FVector2D Center = Bounds.GetCenter();
	const FVector2D Size = Bounds.GetSize();
	for (int32 Edge = 0; Edge < 4; ++Edge)
	{
		const bool bAlongX = Edge < 2;
		const FVector Position(bAlongX ? Center.X : (Edge == 2 ? Bounds.Min.X : Bounds.Max.X),
			bAlongX ? (Edge == 0 ? Bounds.Min.Y : Bounds.Max.Y) : Center.Y, 1.f);
		AStaticMeshActor* Marker = GetWorld()->SpawnActor<AStaticMeshActor>(Position, FRotator::ZeroRotator);
		if (!Marker) continue;
		UStaticMeshComponent* Mesh = Marker->GetStaticMeshComponent();
		Mesh->SetStaticMesh(Cube);
		Mesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		if (Yellow) Mesh->SetMaterial(0, Yellow);
		Marker->SetActorScale3D(bAlongX ? FVector(Size.X / 100.f, .06f, .02f) : FVector(.06f, Size.Y / 100.f, .02f));
	}
	UTextRenderComponent* Sign = NewObject<UTextRenderComponent>(this);
	AddInstanceComponent(Sign);
	Sign->RegisterComponent();
	Sign->SetWorldLocation(FVector(Bounds.Min.X, Bounds.Min.Y, 135.f));
	Sign->SetWorldRotation(FRotator(0.f, 0.f, 0.f));
	Sign->SetWorldSize(45.f);
	Sign->SetTextRenderColor(FColor::Yellow);
	Sign->SetText(FText::FromString(TEXT("PALLET STAGING / 1 → 2 → 3")));
}

bool AForkliftFleetManager::PrepareStagingOperation(AAutomatedForklift* LeadForklift)
{
	if (!GetWorld() || PatrolForklifts.Num() != PatrolFleetSize) return false;
	TArray<APallet*> FloorPallets;
	for (TActorIterator<APallet> It(GetWorld()); It; ++It)
	{
		APallet* Pallet = *It;
		if (Pallet->GetActorLocation().Z < 40.f) FloorPallets.Add(Pallet);
	}
	FloorPallets.Sort([](const APallet& A, const APallet& B) { return A.GetActorLocation().X < B.GetActorLocation().X; });
	TArray<APallet*> Sources;
	for (int32 A = 0; A < FloorPallets.Num() && Sources.IsEmpty(); ++A)
		for (int32 B = A + 1; B < FloorPallets.Num() && Sources.IsEmpty(); ++B)
			for (int32 C = B + 1; C < FloorPallets.Num(); ++C)
			{
				const FVector First = FloorPallets[A]->GetActorLocation();
				const FVector Second = FloorPallets[B]->GetActorLocation();
				const FVector Third = FloorPallets[C]->GetActorLocation();
				if (FMath::Abs(Second.Y - First.Y) > 80.f || FMath::Abs(Third.Y - First.Y) > 80.f ||
					Second.X - First.X < 250.f || Second.X - First.X > 650.f ||
					Third.X - Second.X < 250.f || Third.X - Second.X > 650.f) continue;
				Sources = {FloorPallets[A], FloorPallets[B], FloorPallets[C]};
				break;
			}
	if (Sources.Num() < PatrolFleetSize) return false;
	UE_LOG(LogTemp, Display, TEXT("[FORKLIFT_FLEET] Found staging row: %s, %s, %s"),
		*Sources[0]->GetActorLocation().ToCompactString(), *Sources[1]->GetActorLocation().ToCompactString(),
		*Sources[2]->GetActorLocation().ToCompactString());
	TArray<int32> Zones = {0, 1, 2, 3, 4, 5};
	for (int32 I = Zones.Num() - 1; I > 0; --I) Zones.Swap(I, FMath::RandRange(0, I));
	TArray<FStagingOrder> Planned;
	for (int32 Zone : Zones)
	{
		TArray<int32> EmptySlots;
		for (int32 Slot = 0; Slot < AAutomatedForklift::RackBayCount; ++Slot)
		{
			FBox Deck;
			const int32 Code = Zone * AAutomatedForklift::RackSlotCount + Slot;
			if (!(Zone == 3 && Slot == 19) && !ReservedRackSlots.Contains(Code) &&
				FindSlotDeck(Zone, Slot, Deck) && !IsRackSlotOccupied(Zone, Slot)) EmptySlots.Add(Slot);
		}
		if (EmptySlots.IsEmpty()) continue;
		FStagingOrder Order;
		Order.Pallet = Sources[Planned.Num()];
		Order.Zone = Zone;
		Order.Slot = EmptySlots[FMath::RandHelper(EmptySlots.Num())];
		Planned.Add(Order);
		if (Planned.Num() == PatrolFleetSize) break;
	}
	if (Planned.Num() != PatrolFleetSize) return false;
	StagingOrders = MoveTemp(Planned);
	StagingLeadForklift = LeadForklift;
	StagingWorkerIndex = INDEX_NONE;
	StagingCompletedCount = 0;
	bStagingOperationActive = true;
	bStagingPreparationPending = false;
	FBox2D Bounds(ForceInit);
	for (const FStagingOrder& Order : StagingOrders)
	{
		const FVector P = Order.Pallet->GetActorLocation();
		Bounds += FVector2D(P.X, P.Y);
		ReservedRackSlots.Add(Order.Zone * AAutomatedForklift::RackSlotCount + Order.Slot);
	}
	MarkStagingArea(Bounds.ExpandBy(130.f));
	return true;
}

void AForkliftFleetManager::StartNextStagingWorker()
{
	++StagingWorkerIndex;
	if (!StagingOrders.IsValidIndex(StagingWorkerIndex))
	{
		bStagingOperationActive = false;
		bFleetMoving = bPlayerDeliveryOrderPending || !WorkTasks.IsEmpty();
		StagingPhase = EStagingPhase::Idle;
		const FString Result = FString::Printf(TEXT("편대 팔레트 배송 %d/3건 완료"), StagingCompletedCount);
		if (AAutomatedForklift* Lead = StagingLeadForklift.Get()) Lead->SetFleetOperationMessage(Result);
		UE_LOG(LogTemp, Display, TEXT("[FORKLIFT_FLEET] Sequential staging delivery finished: %d/3."), StagingCompletedCount);
		StagingOrders.Reset();
		return;
	}
	AAutomatedForklift* Worker = PatrolForklifts.IsValidIndex(StagingWorkerIndex) ? PatrolForklifts[StagingWorkerIndex] : nullptr;
	if (!IsValid(Worker))
	{
		const FStagingOrder& Skipped = StagingOrders[StagingWorkerIndex];
		ReservedRackSlots.Remove(Skipped.Zone * AAutomatedForklift::RackSlotCount + Skipped.Slot);
		StartNextStagingWorker();
		return;
	}
	Worker->StopNavigation();
	StagingPhase = EStagingPhase::ToOuterApproach;
	StagingPhaseStartSeconds = GetWorld()->GetTimeSeconds();
	NextStagingRouteAttemptSeconds = NextStagingStatusSeconds = 0.f;
	bStagingRouteIssued = bStagingArrived = false;
	const FStagingOrder& Order = StagingOrders[StagingWorkerIndex];
	Worker->SetFleetOperationMessage(FString::Printf(TEXT("공급 구역 %d번 팔레트 → %c-%02d 배송"), StagingWorkerIndex + 1, TCHAR('A' + Order.Zone), Order.Slot + 1));
	UE_LOG(LogTemp, Display, TEXT("[FORKLIFT_FLEET] Worker %d assigned staging pallet to %c-%02d"), StagingWorkerIndex + 1, TCHAR('A' + Order.Zone), Order.Slot + 1);
}

void AForkliftFleetManager::UpdateStagingOperation()
{
	if (!bStagingOperationActive || !StagingOrders.IsValidIndex(StagingWorkerIndex) ||
		!PatrolForklifts.IsValidIndex(StagingWorkerIndex)) return;
	AAutomatedForklift* Worker = PatrolForklifts[StagingWorkerIndex];
	const FStagingOrder& Order = StagingOrders[StagingWorkerIndex];
	APallet* Pallet = Order.Pallet.Get();
	const float Now = GetWorld()->GetTimeSeconds();
	const auto Fail = [this, Worker, &Order](const FString& Reason)
	{
		Worker->StopFleetWork();
		Worker->SetFleetOperationMessage(FString::Printf(TEXT("공급 구역 작업 중지: %s"), *Reason));
		ReservedRackSlots.Remove(Order.Zone * AAutomatedForklift::RackSlotCount + Order.Slot);
		UE_LOG(LogTemp, Warning, TEXT("[FORKLIFT_FLEET] Staging worker %d failed: %s"), StagingWorkerIndex + 1, *Reason);
		StartNextStagingWorker();
	};
	if (!IsValid(Worker) || !IsValid(Pallet)) { if (IsValid(Worker)) Fail(TEXT("팔레트 또는 지게차 없음")); else StartNextStagingWorker(); return; }
	if (StagingPhase == EStagingPhase::ToOuterApproach || StagingPhase == EStagingPhase::ToPickupApproach)
	{
		if (Now - StagingPhaseStartSeconds > 120.f) { Fail(TEXT("공급 구역 접근 시간 초과")); return; }
		const float Offset = StagingPhase == EStagingPhase::ToOuterApproach ? 500.f : 325.f;
		const FVector Goal(Pallet->GetActorLocation().X - Offset, Pallet->GetActorLocation().Y, Worker->GetActorLocation().Z);
		if (!bStagingRouteIssued)
		{
			if (Now < NextStagingRouteAttemptSeconds) return;
			NextStagingRouteAttemptSeconds = Now + 2.f;
			bStagingRouteIssued = Worker->GoToFleetPickupPoint(Goal);
			if (!bStagingRouteIssued && Now >= NextStagingStatusSeconds)
			{
				NextStagingStatusSeconds = Now + 5.f;
				const FString Reason = Worker->GetNavigationStatus();
				if (AAutomatedForklift* Lead = StagingLeadForklift.Get())
					Lead->SetFleetOperationMessage(FString::Printf(TEXT("%d호차 공급 구역 이동 대기: %s"), StagingWorkerIndex + 1, *Reason));
				UE_LOG(LogTemp, Warning, TEXT("[FORKLIFT_FLEET] Worker %d waiting for staging route: %s"), StagingWorkerIndex + 1, *Reason);
			}
			return;
		}
		if (Worker->IsNavigationActive()) return;
		if (FVector::DistSquared2D(Worker->GetActorLocation(), Goal) > FMath::Square(100.f) ||
			!Worker->GetNavigationStatus().Contains(TEXT("목표 위치에 도착")))
		{
			bStagingRouteIssued = false;
			return;
		}
		if (StagingPhase == EStagingPhase::ToOuterApproach)
		{
			StagingPhase = EStagingPhase::ToPickupApproach;
			bStagingRouteIssued = false;
			NextStagingRouteAttemptSeconds = 0.f;
			StagingPhaseStartSeconds = Now;
		}
		else
		{
			Worker->ToggleAutoPickup();
			StagingPhase = EStagingPhase::Picking;
			StagingPhaseStartSeconds = Now;
		}
		return;
	}
	if (StagingPhase == EStagingPhase::Picking)
	{
		if (Worker->GetAutoPickupState() == EAutoPickupState::Complete && Worker->HasSupportedPallet())
		{
			StagingPhase = EStagingPhase::ToDestination;
			StagingPhaseStartSeconds = Now;
			Worker->GoToStation(Order.Zone, Order.Slot);
			if (!Worker->IsNavigationActive() && !Worker->GetNavigationStatus().Contains(TEXT("이동 준비")) &&
				!Worker->GetNavigationStatus().Contains(TEXT("이동 대기"))) Fail(Worker->GetNavigationStatus());
		}
		else if (Worker->GetAutoPickupState() == EAutoPickupState::Failed || Now - StagingPhaseStartSeconds > 90.f) Fail(Worker->GetAutoPickupStatus());
		return;
	}
	if (StagingPhase == EStagingPhase::ToDestination)
	{
		if (bStagingArrived) { StagingPhase = EStagingPhase::Unloading; StagingPhaseStartSeconds = Now; }
		else if (Now - StagingPhaseStartSeconds > 240.f) Fail(TEXT("목적지 이동 시간 초과"));
		return;
	}
	if (StagingPhase == EStagingPhase::Unloading)
	{
		if (!Worker->HasSupportedPallet() && Worker->GetNavigationStatus().Contains(TEXT("선반 하역 완료")))
		{
			++StagingCompletedCount;
			ReservedRackSlots.Remove(Order.Zone * AAutomatedForklift::RackSlotCount + Order.Slot);
			StartNextStagingWorker();
		}
		else if (Worker->GetNavigationStatus().Contains(TEXT("선반 하역 중지")) || Now - StagingPhaseStartSeconds > 180.f) Fail(Worker->GetNavigationStatus());
	}
}

void AForkliftFleetManager::NotifyPlayerDeliveryOrder(AAutomatedForklift* RequestingForklift, int32 Zone, int32 Slot)
{
	if (!IsValid(RequestingForklift) || PatrolForklifts.Contains(RequestingForklift) ||
		!RequestingForklift->HasSupportedPallet() || Zone != 3 || Slot != 19) return;
	const int32 SlotCode = Zone * AAutomatedForklift::RackSlotCount + Slot;
	if (bPlayerDeliveryOrderPending)
	{
		if (PlayerDeliveryForklift.Get() == RequestingForklift && PlayerDeliverySlotCode == SlotCode) return;
		RequestingForklift->SetFleetOperationMessage(TEXT("다른 D-20 배송 작업이 이미 예약되어 있습니다"));
		return;
	}

	RegisterForklift(RequestingForklift);
	PlayerDeliveryForklift = RequestingForklift;
	PlayerDeliverySlotCode = SlotCode;
	ReservedRackSlots.Add(SlotCode);
	PlayerReservedApproach.Init();
	FBox D20Deck;
	if (FindSlotDeck(Zone, Slot, D20Deck))
	{
		PlayerReservedApproach = D20Deck;
		PlayerReservedApproach = PlayerReservedApproach.ExpandBy(FVector(650.f, 650.f, 160.f));
	}
	bPlayerDeliveryOrderPending = true;
	bFleetMoving = true;
	RequestingForklift->SetFleetOperationMessage((bStagingOperationActive || bStagingPreparationPending)
		? TEXT("D-20 배송 예약: 공급 구역 작업 뒤 다른 팔레트 3건 배정")
		: TEXT("D-20 배송 예약: 다른 팔레트 3건 배정 대기"));
	for (AAutomatedForklift* Patrol : PatrolForklifts)
		if (IsValid(Patrol))
		{
			Patrol->SetFleetProtectedRegion(PlayerReservedApproach, PlayerReservedApproach.IsValid != 0);
			if (!bStagingOperationActive && !bStagingPreparationPending) Patrol->StopNavigation();
		}
	UE_LOG(LogTemp, Display, TEXT("[FORKLIFT_FLEET] Player reserved D-20; assigning separate pickup tasks to three patrol forklifts."));
	TryStartPlayerDeliveryTasks();
}

void AForkliftFleetManager::NotifyStationArrival(AAutomatedForklift* Forklift, int32 Zone, int32 Slot)
{
	if (bStagingOperationActive && StagingOrders.IsValidIndex(StagingWorkerIndex) &&
		PatrolForklifts.IsValidIndex(StagingWorkerIndex) && PatrolForklifts[StagingWorkerIndex] == Forklift &&
		StagingPhase == EStagingPhase::ToDestination &&
		StagingOrders[StagingWorkerIndex].Zone == Zone && StagingOrders[StagingWorkerIndex].Slot == Slot)
	{
		bStagingArrived = true;
		return;
	}
	for (FForkliftWorkTask& Task : WorkTasks)
	{
		if (Task.Forklift.Get() != Forklift) continue;
		if (Task.Phase == EWorkerTaskPhase::ToSource && Task.SourceZone == Zone && Task.SourceSlot == Slot)
		{
			Task.bArrived = true;
			Task.PhaseStartSeconds = GetWorld() ? GetWorld()->GetTimeSeconds() : 0.f;
			Forklift->SetFleetOperationMessage(FString::Printf(TEXT("집품 위치 %c-%02d 도착"), TCHAR('A' + Zone), Slot + 1));
		}
		else if (Task.Phase == EWorkerTaskPhase::ToBuffer && Zone == 5 && Task.BufferSlot == Slot)
		{
			Task.bArrived = true;
			Forklift->SetFleetOperationMessage(FString::Printf(TEXT("임시 적치 F-%02d 하역 시작"), Slot + 1));
		}
		return;
	}
}

bool AForkliftFleetManager::FindSlotDeck(int32 Zone, int32 Slot, FBox& OutDeck) const
{
	OutDeck.Init();
	for (const AAutomatedForklift* Forklift : AllForklifts)
	{
		if (IsValid(Forklift) && Forklift->GetWorkStationSlotDeck(Zone, Slot, OutDeck)) return true;
	}
	return false;
}

bool AForkliftFleetManager::IsRackSlotOccupied(int32 Zone, int32 Slot) const
{
	FBox Deck;
	if (!FindSlotDeck(Zone, Slot, Deck)) return true;
	const auto IsSupportedByFleet = [this](const AActor* Actor)
	{
		for (const AAutomatedForklift* Forklift : AllForklifts)
			if (IsValid(Forklift) && Forklift->IsSupportedPallet(Actor)) return true;
		return false;
	};
	const auto IsOnDeck = [&Deck, &IsSupportedByFleet](const AActor* Pallet)
	{
		if (!IsValid(Pallet) || IsSupportedByFleet(Pallet)) return false;
		const FBox Bounds = Pallet->GetComponentsBoundingBox();
		if (!Bounds.IsValid) return false;
		const FVector Center = Bounds.GetCenter();
		const bool bInsidePlanar = Center.X >= Deck.Min.X - 55.f && Center.X <= Deck.Max.X + 55.f &&
			Center.Y >= Deck.Min.Y - 55.f && Center.Y <= Deck.Max.Y + 55.f;
		const bool bAtShelfHeight = Center.Z >= Deck.Max.Z - 30.f && Center.Z <= Deck.Max.Z + 115.f;
		return bInsidePlanar && bAtShelfHeight;
	};
	for (TActorIterator<APallet> It(GetWorld()); It; ++It) if (IsOnDeck(*It)) return true;
	for (TActorIterator<AWoodPallet> It(GetWorld()); It; ++It) if (IsOnDeck(*It)) return true;
	return false;
}

void AForkliftFleetManager::TryStartPlayerDeliveryTasks()
{
	if (ConfiguredWorkerCount < PatrolFleetSize) return;
	if (bStagingOperationActive || bStagingPreparationPending || !bPlayerDeliveryOrderPending || !WorkTasks.IsEmpty() || !GetWorld()) return;
	const float Now = GetWorld()->GetTimeSeconds();
	if (LastDispatchAttemptSeconds >= 0.f && Now - LastDispatchAttemptSeconds < 2.f) return;
	LastDispatchAttemptSeconds = Now;
	if (PatrolForklifts.Num() != PatrolFleetSize)
	{
		if (AAutomatedForklift* PlayerForklift = PlayerDeliveryForklift.Get()) DeployFleet(PlayerForklift);
		if (PatrolForklifts.Num() != PatrolFleetSize) return;
	}

	struct FSlotCandidate { int32 Zone; int32 Slot; FBox Deck; };
	TArray<FSlotCandidate> Sources;
	for (int32 Zone = 0; Zone < 5; ++Zone)
	{
		for (int32 Slot = 0; Slot < AAutomatedForklift::RackSlotCount; ++Slot)
		{
			const int32 Code = Zone * AAutomatedForklift::RackSlotCount + Slot;
			if (Code == PlayerDeliverySlotCode || ReservedRackSlots.Contains(Code) || FailedSourceSlots.Contains(Code)) continue;
			FBox Deck;
			if (!FindSlotDeck(Zone, Slot, Deck) || !IsRackSlotOccupied(Zone, Slot)) continue;
			if (PlayerReservedApproach.IsValid && PlayerReservedApproach.IsInside(FVector(Deck.GetCenter().X, Deck.GetCenter().Y, PlayerReservedApproach.GetCenter().Z))) continue;
			Sources.Add({Zone, Slot, Deck});
		}
	}
	TArray<FSlotCandidate> Buffers;
	for (int32 Slot = 0; Slot < AAutomatedForklift::RackSlotCount; ++Slot)
	{
		const int32 Code = 5 * AAutomatedForklift::RackSlotCount + Slot;
		FBox Deck;
		if (!ReservedRackSlots.Contains(Code) && FindSlotDeck(5, Slot, Deck) && !IsRackSlotOccupied(5, Slot))
			Buffers.Add({5, Slot, Deck});
	}
	if (Sources.Num() < PatrolFleetSize || Buffers.Num() < PatrolFleetSize)
	{
		if (AAutomatedForklift* PlayerForklift = PlayerDeliveryForklift.Get())
			PlayerForklift->SetFleetOperationMessage(FString::Printf(TEXT("작업 대기: A-E 적재 팔레트 %d/3, F 임시 적치 빈자리 %d/3"), Sources.Num(), Buffers.Num()));
		return;
	}

	TArray<int32> UsedSources;
	for (int32 WorkerIndex = 0; WorkerIndex < PatrolFleetSize; ++WorkerIndex)
	{
		AAutomatedForklift* Worker = PatrolForklifts[WorkerIndex];
		if (!IsValid(Worker)) return;
		int32 BestSource = INDEX_NONE;
		double BestDistance = TNumericLimits<double>::Max();
		for (int32 CandidateIndex = 0; CandidateIndex < Sources.Num(); ++CandidateIndex)
		{
			if (UsedSources.Contains(CandidateIndex)) continue;
			const double Distance = FVector::DistSquared2D(Worker->GetActorLocation(), Sources[CandidateIndex].Deck.GetCenter());
			if (Distance < BestDistance) { BestDistance = Distance; BestSource = CandidateIndex; }
		}
		if (BestSource == INDEX_NONE) return;
		UsedSources.Add(BestSource);
		const FSlotCandidate& Source = Sources[BestSource];
		const FSlotCandidate& Buffer = Buffers[WorkerIndex];
		FForkliftWorkTask& Task = WorkTasks.AddDefaulted_GetRef();
		Task.Forklift = Worker;
		Task.SourceZone = Source.Zone;
		Task.SourceSlot = Source.Slot;
		Task.BufferSlot = Buffer.Slot;
		Task.Phase = EWorkerTaskPhase::ToSource;
		Task.PhaseStartSeconds = Now;
		ReservedRackSlots.Add(Source.Zone * AAutomatedForklift::RackSlotCount + Source.Slot);
		ReservedRackSlots.Add(Buffer.Zone * AAutomatedForklift::RackSlotCount + Buffer.Slot);
		Worker->StopNavigation();
		Worker->SetFleetOperationMessage(FString::Printf(TEXT("팔레트 집품 작업: %c-%02d → F-%02d"), TCHAR('A' + Source.Zone), Source.Slot + 1, Buffer.Slot + 1));
		Worker->GoToStation(Source.Zone, Source.Slot);
	}
	if (AAutomatedForklift* PlayerForklift = PlayerDeliveryForklift.Get())
		PlayerForklift->SetFleetOperationMessage(TEXT("D-20 배송 중 · 순찰 지게차 3대 집품 작업 배정 완료"));
	UE_LOG(LogTemp, Display, TEXT("[FORKLIFT_FLEET] Assigned three distinct rack pallet pickups; D-20 reserved and F-row buffer slots allocated."));
}

void AForkliftFleetManager::ReleaseWorkerTaskSlots(const FForkliftWorkTask& Task)
{
	ReservedRackSlots.Remove(Task.SourceZone * AAutomatedForklift::RackSlotCount + Task.SourceSlot);
	ReservedRackSlots.Remove(5 * AAutomatedForklift::RackSlotCount + Task.BufferSlot);
}

void AForkliftFleetManager::CompleteWorkerTask(int32 TaskIndex)
{
	if (!WorkTasks.IsValidIndex(TaskIndex)) return;
	FForkliftWorkTask Task = WorkTasks[TaskIndex];
	if (AAutomatedForklift* Worker = Task.Forklift.Get())
		Worker->SetFleetOperationMessage(FString::Printf(TEXT("작업 완료: %c-%02d → F-%02d"), TCHAR('A' + Task.SourceZone), Task.SourceSlot + 1, Task.BufferSlot + 1));
	ReleaseWorkerTaskSlots(Task);
	WorkTasks.RemoveAtSwap(TaskIndex);
}

void AForkliftFleetManager::FailWorkerTask(int32 TaskIndex, const FString& Reason)
{
	if (!WorkTasks.IsValidIndex(TaskIndex)) return;
	FForkliftWorkTask Task = WorkTasks[TaskIndex];
	if (AAutomatedForklift* Worker = Task.Forklift.Get())
	{
		Worker->StopFleetWork();
		Worker->SetFleetOperationMessage(FString::Printf(TEXT("작업 중지: %s"), *Reason));
	}
	FailedSourceSlots.Add(Task.SourceZone * AAutomatedForklift::RackSlotCount + Task.SourceSlot);
	ReleaseWorkerTaskSlots(Task);
	UE_LOG(LogTemp, Warning, TEXT("[FORKLIFT_FLEET] Worker task failed: source %c-%02d, %s"), TCHAR('A' + Task.SourceZone), Task.SourceSlot + 1, *Reason);
	WorkTasks.RemoveAtSwap(TaskIndex);
}

void AForkliftFleetManager::UpdatePlayerDeliveryTasks(float DeltaSeconds)
{
	const float Now = GetWorld() ? GetWorld()->GetTimeSeconds() : 0.f;
	for (int32 Index = WorkTasks.Num() - 1; Index >= 0; --Index)
	{
		if (!WorkTasks.IsValidIndex(Index)) continue;
		FForkliftWorkTask& Task = WorkTasks[Index];
		AAutomatedForklift* Worker = Task.Forklift.Get();
		if (!IsValid(Worker)) { FailWorkerTask(Index, TEXT("지게차를 찾을 수 없음")); continue; }
		switch (Task.Phase)
		{
		case EWorkerTaskPhase::ToSource:
			if (Task.bArrived)
			{
				Task.Phase = EWorkerTaskPhase::WaitForPickupHeight;
				Task.PhaseStartSeconds = Now;
			}
			else if (Now - Task.PhaseStartSeconds > 240.f) FailWorkerTask(Index, TEXT("집품 위치까지 이동 시간 초과"));
			break;
		case EWorkerTaskPhase::WaitForPickupHeight:
			if (!Worker->IsRackHeightAlignmentActive())
			{
				Worker->ToggleAutoPickup();
				if (Worker->GetAutoPickupState() == EAutoPickupState::Detecting)
				{
					Task.Phase = EWorkerTaskPhase::Picking;
					Task.PhaseStartSeconds = Now;
					Worker->SetFleetOperationMessage(TEXT("팔레트 위치·삽입구 자동 인식 중"));
				}
				else FailWorkerTask(Index, Worker->GetAutoPickupStatus());
			}
			else if (Now - Task.PhaseStartSeconds > 45.f) FailWorkerTask(Index, TEXT("선반 높이 자동 정렬 시간 초과"));
			break;
		case EWorkerTaskPhase::Picking:
			if (Worker->GetAutoPickupState() == EAutoPickupState::Complete && Worker->HasSupportedPallet())
			{
				Task.Phase = EWorkerTaskPhase::ToBuffer;
				Task.bArrived = false;
				Task.PhaseStartSeconds = Now;
				Worker->SetFleetOperationMessage(FString::Printf(TEXT("집품 완료 · F-%02d 임시 적치 이동"), Task.BufferSlot + 1));
				Worker->GoToStation(5, Task.BufferSlot);
			}
			else if (Worker->GetAutoPickupState() == EAutoPickupState::Failed || Now - Task.PhaseStartSeconds > 90.f)
				FailWorkerTask(Index, Worker->GetAutoPickupStatus());
			break;
		case EWorkerTaskPhase::ToBuffer:
			if (Task.bArrived)
			{
				Task.Phase = EWorkerTaskPhase::Unloading;
				Task.PhaseStartSeconds = Now;
			}
			else if (Now - Task.PhaseStartSeconds > 240.f) FailWorkerTask(Index, TEXT("임시 적치 구역까지 이동 시간 초과"));
			break;
		case EWorkerTaskPhase::Unloading:
			if (!Worker->IsNavigationActive() && !Worker->HasSupportedPallet())
			{
				if (Worker->GetNavigationStatus().Contains(TEXT("선반 하역 완료"))) CompleteWorkerTask(Index);
				else if (Worker->GetNavigationStatus().Contains(TEXT("선반 하역 중지"))) FailWorkerTask(Index, Worker->GetNavigationStatus());
			}
			else if (Now - Task.PhaseStartSeconds > 180.f) FailWorkerTask(Index, TEXT("임시 적치 하역 시간 초과"));
			break;
		}
	}
	if (bPlayerDeliveryOrderPending)
	{
		TryStartPlayerDeliveryTasks();
		if (AAutomatedForklift* Player = PlayerDeliveryForklift.Get(); Player &&
			!Player->HasSupportedPallet() && !Player->IsNavigationActive() &&
			Player->GetNavigationStatus().Contains(TEXT("선반 하역 완료")))
		{
			ReservedRackSlots.Remove(PlayerDeliverySlotCode);
			PlayerDeliverySlotCode = INDEX_NONE;
			PlayerReservedApproach.Init();
			for (AAutomatedForklift* Patrol : PatrolForklifts)
				if (IsValid(Patrol)) Patrol->SetFleetProtectedRegion(FBox(ForceInit), false);
			Player->SetFleetOperationMessage(TEXT("D-20 배송 완료"));
			PlayerDeliveryForklift.Reset();
			bPlayerDeliveryOrderPending = false;
			UE_LOG(LogTemp, Display, TEXT("[FORKLIFT_FLEET] Player pallet is settled at D-20; destination and approach reservation released."));
		}
	}
	else if (WorkTasks.IsEmpty())
	{
		FailedSourceSlots.Reset();
	}
}

void AForkliftFleetManager::UpdateDeadlockHandling(float DeltaSeconds)
{
	for (int32 A = 0; A < AllForklifts.Num(); ++A)
	{
		AAutomatedForklift* First = AllForklifts[A];
		if (!IsValid(First) || (!First->IsNavigationActive() && !First->IsFleetPickupActive())) continue;
		for (int32 B = A + 1; B < AllForklifts.Num(); ++B)
		{
			AAutomatedForklift* Second = AllForklifts[B];
			if (!IsValid(Second) || (!Second->IsNavigationActive() && !Second->IsFleetPickupActive())) continue;
			const bool bFirstYielding = First->SafetyInterlockStatus.Contains(TEXT("통행 양보 정지")) ||
				First->SafetyInterlockStatus.Contains(TEXT("D-20 배송 통로 우선권"));
			const bool bSecondYielding = Second->SafetyInterlockStatus.Contains(TEXT("통행 양보 정지")) ||
				Second->SafetyInterlockStatus.Contains(TEXT("D-20 배송 통로 우선권"));
			const bool bSameConflict = (bFirstYielding && First->SafetyInterlockStatus.Contains(Second->GetName())) ||
				(bSecondYielding && Second->SafetyInterlockStatus.Contains(First->GetName()));
			const bool bBothStopped = FMath::Abs(First->GetCurrentForwardSpeedCmPerSec()) < 2.f &&
				FMath::Abs(Second->GetCurrentForwardSpeedCmPerSec()) < 2.f;
			const bool bClose = FVector::DistSquared2D(First->GetActorLocation(), Second->GetActorLocation()) < FMath::Square(700.f);
			const uint32 Low = static_cast<uint32>(FMath::Min(First->GetFleetId(), Second->GetFleetId()));
			const uint32 High = static_cast<uint32>(FMath::Max(First->GetFleetId(), Second->GetFleetId()));
			const uint64 PairKey = (static_cast<uint64>(Low) << 32) | High;
			if (bClose && bSameConflict && bBothStopped)
			{
				float& BlockedFor = BlockedPairSeconds.FindOrAdd(PairKey);
				BlockedFor += DeltaSeconds;
				if (BlockedFor >= 4.f)
				{
					// Higher priority wins. For equal priority, the earlier request
					// wins; rowid and finally fleet ID make exact ties deterministic.
					const auto YieldsTo = [](const AAutomatedForklift* Left, const AAutomatedForklift* Right)
					{
						if (Left->HasFleetTaskRank() != Right->HasFleetTaskRank()) return !Left->HasFleetTaskRank();
						if (Left->HasFleetTaskRank())
						{
							if (Left->GetFleetTaskPriority() != Right->GetFleetTaskPriority()) return Left->GetFleetTaskPriority() < Right->GetFleetTaskPriority();
							if (Left->GetFleetTaskCreated() != Right->GetFleetTaskCreated()) return Left->GetFleetTaskCreated() > Right->GetFleetTaskCreated();
							if (Left->GetFleetTaskEnqueueOrder() != Right->GetFleetTaskEnqueueOrder()) return Left->GetFleetTaskEnqueueOrder() > Right->GetFleetTaskEnqueueOrder();
						}
						return Left->GetFleetId() > Right->GetFleetId();
					};
					AAutomatedForklift* Yielder = YieldsTo(First, Second) ? First : Second;
					AAutomatedForklift* Winner = Yielder == First ? Second : First;
					UE_LOG(LogTemp, Warning, TEXT("[FLEET_YIELD] yield=F-%02d priority=%d created=%.6f order=%lld winner=F-%02d priority=%d created=%.6f order=%lld"),
						Yielder->GetFleetId() + 1, Yielder->GetFleetTaskPriority(), Yielder->GetFleetTaskCreated(), Yielder->GetFleetTaskEnqueueOrder(),
						Winner->GetFleetId() + 1, Winner->GetFleetTaskPriority(), Winner->GetFleetTaskCreated(), Winner->GetFleetTaskEnqueueOrder());
					if (Yielder->TryFleetDeadlockYield(TEXT("다중 지게차 통로 교착 해소")))
					{
						BlockedPairSeconds.Remove(PairKey);
					}
					else
					{
						Yielder->SafetyInterlockStatus = TEXT("교착 대기: 후진 공간이 확보되지 않아 안전 정지 유지");
						BlockedFor = 0.f;
					}
				}
			}
			else
			{
				BlockedPairSeconds.Remove(PairKey);
			}
		}
	}
}

void AForkliftFleetManager::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	if (bParkingDeploymentPending && GetWorld() && GetWorld()->GetTimeSeconds() >= NextParkingAttemptSeconds)
	{
		NextParkingAttemptSeconds = GetWorld()->GetTimeSeconds() + 5.f;
		if (!ParkingLead.IsValid()) bParkingDeploymentPending = false;
		else if (DeployFleet(ParkingLead.Get(), 2)) { bParkingDeploymentPending = false; ParkingLead->SetFleetOperationMessage(TEXT("지게차 2·3번 대기 위치 배치 완료")); }
	}
	AllForklifts.RemoveAll([](const TObjectPtr<AAutomatedForklift>& Forklift) { return !IsValid(Forklift); });
	PatrolForklifts.RemoveAll([](const TObjectPtr<AAutomatedForklift>& Forklift) { return !IsValid(Forklift); });
	if (bStagingPreparationPending)
	{
		AAutomatedForklift* Lead = StagingLeadForklift.Get();
		if (IsValid(Lead) && PrepareStagingOperation(Lead)) StartNextStagingWorker();
		else if (!IsValid(Lead) || GetWorld()->GetTimeSeconds() - StagingPreparationStartSeconds > 30.f)
		{
			bStagingPreparationPending = false;
			bFleetMoving = bPlayerDeliveryOrderPending || !WorkTasks.IsEmpty();
			if (IsValid(Lead)) Lead->SetFleetOperationMessage(TEXT("공급 구역 팔레트 3장 또는 빈 선반 3곳을 찾지 못했습니다"));
			UE_LOG(LogTemp, Warning, TEXT("[FORKLIFT_FLEET] Staging preparation timed out: no aligned floor pallets or three free rack slots."));
		}
	}
	if (bStagingOperationActive) UpdateStagingOperation();
	UpdatePlayerDeliveryTasks(DeltaSeconds);
	if (!bFleetMoving) return;
	DeadlockCheckElapsed += DeltaSeconds;
	if (DeadlockCheckElapsed < 1.f) return;
	const float Elapsed = DeadlockCheckElapsed;
	DeadlockCheckElapsed = 0.f;
	UpdateDeadlockHandling(Elapsed);
}
