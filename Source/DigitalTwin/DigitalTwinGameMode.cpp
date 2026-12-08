// Copyright Epic Games, Inc. All Rights Reserved.

#include "DigitalTwinGameMode.h"
#include "Forklift/AutomatedForklift.h"
#include "Forklift/ForkliftFleetManager.h"
#include "Forklift/ForkliftSafetyZone.h"
#include "Engine/StaticMeshActor.h"
#include "Forklift/ForkliftPlayerController.h"
#include "Forklift/ForkliftSensorHUD.h"
#include "EngineUtils.h"
#include "GameFramework/PlayerStart.h"
#include "GameFramework/PlayerController.h"

ADigitalTwinGameMode::ADigitalTwinGameMode()
{
	// Prevent the top-down template pawn/controller from being created for Map1.
	DefaultPawnClass = nullptr;
	PlayerControllerClass = AForkliftPlayerController::StaticClass();
	HUDClass = AForkliftSensorHUD::StaticClass();
}

void ADigitalTwinGameMode::BeginPlay()
{
	Super::BeginPlay();
	FindOrSpawnForklift();
	if (AAutomatedForklift* Lead = FindOrSpawnForklift())
	{
		FActorSpawnParameters SpawnParams;
		SpawnParams.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		FleetManager = GetWorld()->SpawnActor<AForkliftFleetManager>(AForkliftFleetManager::StaticClass(), FVector::ZeroVector, FRotator::ZeroRotator, SpawnParams);
		if (IsValid(FleetManager))
		{
			FString FleetResult;
			FleetManager->SetTotalVehicleCount(Lead, 3, FleetResult);
		}
	}
	// The merged Factory map predates the traffic-safety actors. Build the
	// marked zones during play without overwriting the user's open level.
	bool bHasSafetyZone = false;
	for (TActorIterator<AForkliftSafetyZone> It(GetWorld()); It; ++It) { bHasSafetyZone = true; break; }
	if (!bHasSafetyZone && GetWorld()->GetMapName().Contains(TEXT("Factory")))
	{
		for (TActorIterator<AStaticMeshActor> It(GetWorld()); It; ++It)
		{
			if (It->GetActorLabel() != TEXT("Factory_Floor")) continue;
			FVector Origin, Extent;
			It->GetActorBounds(false, Origin, Extent);
			const float FrontY = Origin.Y - Extent.Y + 1300.f;
			const float FloorZ = Origin.Z + Extent.Z;
			AForkliftSafetyZone* Slow = GetWorld()->SpawnActor<AForkliftSafetyZone>(
				AForkliftSafetyZone::StaticClass(), FVector(Origin.X - 3400.f, FrontY + 100.f, FloorZ + 160.f), FRotator::ZeroRotator);
			if (Slow) Slow->Configure(EForkliftSafetyZoneType::SpeedLimit, TEXT("검사장 저속"), FVector(600.f, 650.f, 190.f), 60.f);
			AForkliftSafetyZone* Restricted = GetWorld()->SpawnActor<AForkliftSafetyZone>(
				AForkliftSafetyZone::StaticClass(), FVector(Origin.X - 1300.f, FrontY - 500.f, FloorZ + 100.f), FRotator::ZeroRotator);
			if (Restricted) Restricted->Configure(EForkliftSafetyZoneType::NoEntry, TEXT("생산 작업대 진입 금지"), FVector(230.f, 125.f, 150.f), 0.f);
			UE_LOG(LogTemp, Display, TEXT("[FACTORY_SAFETY] Spawned Factory inspection speed and production workbench no-entry zones"));
			break;
		}
	}
	PossessForklift(GetWorld()->GetFirstPlayerController());
}

void ADigitalTwinGameMode::PostLogin(APlayerController* NewPlayer)
{
	Super::PostLogin(NewPlayer);
	PossessForklift(NewPlayer);
}

AAutomatedForklift* ADigitalTwinGameMode::FindOrSpawnForklift()
{
	if (IsValid(ActiveForklift))
	{
		return ActiveForklift;
	}

	// A forklift authored in Map1 wins over runtime creation.
	for (TActorIterator<AAutomatedForklift> It(GetWorld()); It; ++It)
	{
		ActiveForklift = *It;
		return ActiveForklift;
	}

	FVector SpawnLocation(0.f, 0.f, 55.f); // Body collision is centred on this location and clears a floor at Z=0.
	FRotator SpawnRotation = FRotator::ZeroRotator;
	for (TActorIterator<APlayerStart> It(GetWorld()); It; ++It)
	{
		SpawnLocation = It->GetActorLocation() + FVector(0.f, 0.f, 55.f);
		SpawnRotation = It->GetActorRotation();
		break;
	}

	FActorSpawnParameters SpawnParameters;
	SpawnParameters.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AdjustIfPossibleButAlwaysSpawn;
	ActiveForklift = GetWorld()->SpawnActor<AAutomatedForklift>(AAutomatedForklift::StaticClass(), SpawnLocation, SpawnRotation, SpawnParameters);
	return ActiveForklift;
}

void ADigitalTwinGameMode::PossessForklift(APlayerController* PlayerController)
{
	if (!PlayerController)
	{
		return;
	}

	if (AAutomatedForklift* Forklift = FindOrSpawnForklift())
	{
		if (PlayerController->GetPawn() != Forklift)
		{
			PlayerController->Possess(Forklift);
		}
	}
}
