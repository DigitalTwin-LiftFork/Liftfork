#include "Forklift/AutomatedForklift.h"
#include "Forklift/Pallet.h"
#include "Forklift/ForkliftTransportComponent.h"
#include "Components/BoxComponent.h"
#include "Engine/World.h"

namespace
{
struct FDockSample { FVector P; float Yaw; float Direction; bool bFinal; };
struct FDockCandidate { TArray<FDockSample> Points; float Cost = 0.f; };
double Wrap(double A) { A = FMath::Fmod(A, 2.0 * UE_PI); return A < 0 ? A + 2.0 * UE_PI : A; }

// Bounded-curvature circle/tangent connections, evaluated in both travel directions.
// Reference: Dubins CSC/CCC families (PythonRobotics Dubins path documentation).
TArray<FDockCandidate> Connections(const FVector& Start, double StartYaw, const FVector& Finish, double FinishYaw, double Radius, bool bReverse)
{
    const double Direction = bReverse ? -1.0 : 1.0;
    const double TravelYaw = StartYaw + (bReverse ? UE_PI : 0);
    const double Bearing = FMath::Atan2(Finish.Y - Start.Y, Finish.X - Start.X);
    const double A = Wrap(TravelYaw - Bearing), B = Wrap(FinishYaw + (bReverse ? UE_PI : 0) - Bearing);
    const double D = FVector::Dist2D(Start, Finish) / Radius;
    const double SA = FMath::Sin(A), SB = FMath::Sin(B), CA = FMath::Cos(A), CB = FMath::Cos(B), C = FMath::Cos(A - B);
    TArray<FDockCandidate> Result;
    const auto Add = [&](double T, double P, double Q, int L, int M, int N)
    {
        FDockCandidate Candidate;
		Candidate.Cost = (T + P + Q) * Radius + (bReverse ? 700.f : 0.f) + (M != 0 ? 300.f : 0.f);
        FVector Position = Start;
        double Yaw = TravelYaw;
        Candidate.Points.Add({Position, static_cast<float>(StartYaw), static_cast<float>(Direction), false});
        const double Lengths[] = {T, P, Q}; const int Turns[] = {L, M, N};
        for (int Part = 0; Part < 3; ++Part)
        {
            double Remaining = Lengths[Part] * Radius;
            while (Remaining > .0001)
            {
                const double Step = FMath::Min(10.0, Remaining);
                const double Curvature = Turns[Part] / Radius;
                if (Turns[Part] == 0)
                    Position += FVector(FMath::Cos(Yaw), FMath::Sin(Yaw), 0) * Step;
                else
                {
                    const double NextYaw = Yaw + Curvature * Step;
                    Position.X += (FMath::Sin(NextYaw) - FMath::Sin(Yaw)) / Curvature;
                    Position.Y += (-FMath::Cos(NextYaw) + FMath::Cos(Yaw)) / Curvature;
                    Yaw = NextYaw;
                }
                Candidate.Points.Add({Position, static_cast<float>(FMath::UnwindRadians(Yaw - (bReverse ? UE_PI : 0))), static_cast<float>(Direction), false});
                Remaining -= Step;
            }
        }
        // Reject any numerical/geometry failure instead of snapping the vehicle pose.
        if (FVector::Dist2D(Position, Finish) < .1 && FMath::Abs(FMath::UnwindRadians(Yaw - (FinishYaw + (bReverse ? UE_PI : 0)))) < .001)
            Result.Add(MoveTemp(Candidate));
    };
    double Square = 2 + D*D - 2*C + 2*D*(SA-SB);
    if (Square >= 0) { const double U = FMath::Atan2(CB-CA,D+SA-SB); Add(Wrap(U-A),FMath::Sqrt(Square),Wrap(B-U),1,0,1); }
    Square = 2 + D*D - 2*C + 2*D*(SB-SA);
    if (Square >= 0) { const double U = FMath::Atan2(CA-CB,D-SA+SB); Add(Wrap(A-U),FMath::Sqrt(Square),Wrap(U-B),-1,0,-1); }
    Square = D*D - 2 + 2*C + 2*D*(SA+SB);
    if (Square >= 0) { const double P = FMath::Sqrt(Square), U = FMath::Atan2(-CA-CB,D+SA+SB)-FMath::Atan2(-2.0,P); Add(Wrap(U-A),P,Wrap(U-B),1,0,-1); }
    Square = D*D - 2 + 2*C - 2*D*(SA+SB);
    if (Square >= 0) { const double P = FMath::Sqrt(Square), U = FMath::Atan2(CA+CB,D-SA-SB)-FMath::Atan2(2.0,P); Add(Wrap(A-U),P,Wrap(B-U),-1,0,1); }
    double V = (6-D*D+2*C+2*D*(SA-SB))/8;
    if (FMath::Abs(V) <= 1) { const double P=Wrap(2*UE_PI-FMath::Acos(V)), T=Wrap(A-FMath::Atan2(CA-CB,D-SA+SB)+P*.5); Add(T,P,Wrap(A-B-T+P),-1,1,-1); }
    V = (6-D*D+2*C+2*D*(-SA+SB))/8;
    if (FMath::Abs(V) <= 1) { const double P=Wrap(2*UE_PI-FMath::Acos(V)), T=Wrap(-A-FMath::Atan2(CA-CB,D+SA-SB)+P*.5); Add(T,P,Wrap(B-A-T+P),1,-1,1); }
    return Result;
}
}

bool AAutomatedForklift::IsDockingPoseClear(const FVector& Position, float YawDegrees) const
{
    FCollisionQueryParams Params(SCENE_QUERY_STAT(DockingPose), false, this);
    for (const auto& Load : SupportedLoadActors) if (Load.IsValid()) Params.AddIgnoredActor(Load.Get());
    if (IsValid(CarriedPallet.Get())) Params.AddIgnoredActor(CarriedPallet.Get());
    FCollisionObjectQueryParams Objects;
    Objects.AddObjectTypesToQuery(ECC_WorldStatic); Objects.AddObjectTypesToQuery(ECC_WorldDynamic); Objects.AddObjectTypesToQuery(ECC_PhysicsBody);
    FHitResult Floor;
    if (!GetWorld()->LineTraceSingleByObjectType(Floor, Position + FVector(0,0,20), Position - FVector(0,0,120), Objects, Params) || Floor.ImpactNormal.Z < .9f)
        return false;
    const FTransform Pose(FRotator(0,YawDegrees,0), Position, GetActorScale3D());
    for (const UBoxComponent* Part : {BodyCollision.Get(), LeftSupportLegCollision.Get(), RightSupportLegCollision.Get(), LeftForkCollision.Get(), RightForkCollision.Get(), ForkBackrestCollision.Get(), LeftMastRailCollision.Get(), RightMastRailCollision.Get()})
    {
        const FTransform Relative = Part->GetComponentTransform().GetRelativeTransform(GetActorTransform());
        const FTransform End = Relative * Pose;
        if (GetWorld()->OverlapAnyTestByObjectType(End.GetLocation(), End.GetRotation(), Objects, FCollisionShape::MakeBox(Part->GetScaledBoxExtent()), Params)) return false;
    }
    TArray<UBoxComponent*> LoadShapes;
    GetSupportedPalletShapes(LoadShapes);
    for (const UBoxComponent* Shape : LoadShapes)
    {
        const FTransform End = Shape->GetComponentTransform().GetRelativeTransform(GetActorTransform()) * Pose;
        if (GetWorld()->OverlapAnyTestByObjectType(End.GetLocation(), End.GetRotation(), Objects, FCollisionShape::MakeBox(Shape->GetScaledBoxExtent()), Params)) return false;
    }
    return true;
}

bool AAutomatedForklift::PlanDockingRoute()
{
    if (!FactoryServiceGoal.IsSet() || !FactoryServiceHeading.IsSet()) return false;
    const FVector Goal = FactoryServiceGoal.GetValue();
    const double GoalYaw = FMath::DegreesToRadians(FactoryServiceHeading.GetValue());
    const FVector Forward(FMath::Cos(GoalYaw),FMath::Sin(GoalYaw),0);
    const FVector Delta = Goal - GetActorLocation();
    const double Along = FVector::DotProduct(Delta,Forward);
    const double Cross = FMath::Abs(FVector::CrossProduct(Delta,Forward).Z);
    const double HeadingError = FMath::Abs(FMath::FindDeltaAngleDegrees(GetActorRotation().Yaw,FactoryServiceHeading.GetValue()));
    TArray<FDockCandidate> Candidates;
    if (Along >= 0 && Cross < 1.5 && HeadingError < 2.f)
    {
        FDockCandidate Straight;
        const int Count=FMath::Max(1,FMath::CeilToInt(Delta.Size2D()/10.f));
        for (int I=0; I<=Count; ++I) Straight.Points.Add({FMath::Lerp(GetActorLocation(),Goal,static_cast<float>(I)/Count),static_cast<float>(GoalYaw),1.f,true});
        Straight.Cost=Delta.Size2D(); Candidates.Add(MoveTemp(Straight));
    }
    for (float StagingDistance : {0.f, 150.f, 350.f})
    for (float RadiusScale : {1.2f,1.5f}) for (bool Reverse : {true,false})
    {
        const FVector Staging = Goal - Forward * StagingDistance;
        TArray<FDockCandidate> Paths = Connections(GetActorLocation(), FMath::DegreesToRadians(GetActorRotation().Yaw), Staging, GoalYaw, Motion.AutoFrontTurningRadiusCm*RadiusScale,Reverse);
        for (FDockCandidate& Path : Paths)
        {
            if (StagingDistance == 0.f)
            {
                for (int32 I = FMath::Max(0, Path.Points.Num() - 11); I < Path.Points.Num(); ++I)
                    Path.Points[I].bFinal = true;
            }
            else
            {
                const int32 Steps = FMath::RoundToInt(StagingDistance / 10.f);
                for (int32 I = 1; I <= Steps; ++I)
                    Path.Points.Add({Staging + Forward * (I * 10.f), static_cast<float>(GoalYaw), 1.f, true});
                Path.Cost += StagingDistance;
            }
            Candidates.Add(MoveTemp(Path));
        }
    }
    // A short reverse setup can clear a rack corner without driving a full
    // forward loop around the outbound bay. Validate every reversed pose below.
    for (float BackDistance : {100.f, 200.f, 300.f})
    for (float RadiusScale : {1.2f, 1.5f})
    {
        const FVector Backed = GetActorLocation() - GetActorForwardVector() * BackDistance;
        TArray<FDockCandidate> Paths = Connections(Backed, FMath::DegreesToRadians(GetActorRotation().Yaw),
            Goal, GoalYaw, Motion.AutoFrontTurningRadiusCm * RadiusScale, false);
        for (FDockCandidate& Path : Paths)
        {
            TArray<FDockSample> Setup;
            const int32 Steps = FMath::RoundToInt(BackDistance / 10.f);
            for (int32 I = 0; I <= Steps; ++I)
                Setup.Add({GetActorLocation() - GetActorForwardVector() * (I * 10.f),
                    static_cast<float>(FMath::DegreesToRadians(GetActorRotation().Yaw)), -1.f, false});
            Setup.Append(Path.Points);
            Path.Points = MoveTemp(Setup);
            for (int32 I = FMath::Max(0, Path.Points.Num() - 11); I < Path.Points.Num(); ++I)
                Path.Points[I].bFinal = true;
            Path.Cost += BackDistance + 80.f;
            Candidates.Add(MoveTemp(Path));
        }
    }
    Candidates.Sort([](const FDockCandidate& A,const FDockCandidate& B){ return A.Cost<B.Cost; });
    for (const FDockCandidate& Candidate : Candidates)
    {
        bool Clear=true;
        for (const FDockSample& Point : Candidate.Points)
            if (!IsDockingPoseClear(Point.P,FMath::RadiansToDegrees(Point.Yaw))) { Clear=false; break; }
        if (!Clear) continue;
        DockingRoute.Reset();
        for (const FDockSample& Point : Candidate.Points) DockingRoute.Add({Point.P,FMath::RadiansToDegrees(Point.Yaw),Point.Direction,Point.bFinal});
        DockingRouteIndex=0;
        DockingProgressPosition=GetActorLocation(); DockingProgressTime=GetWorld()->GetTimeSeconds();
        UE_LOG(LogTemp,Log,TEXT("Docking pose route ready: %.0fcm, %d poses, first direction %.0f, start=%s yaw=%.2f goal=%s"),Candidate.Cost,DockingRoute.Num(),DockingRoute[0].Direction,*GetActorLocation().ToCompactString(),GetActorRotation().Yaw,*Goal.ToCompactString());
        return true;
    }
    return false;
}

void AAutomatedForklift::UpdateDockingRoute(float Dt)
{
    DriveInput=SteerInput=0.f;
    if (!FactoryServiceGoal.IsSet()) return;
    const float ArrivalDistance = bServiceUnload ? 15.f : 1.5f;
    const float ArrivalYaw = bServiceUnload ? 8.f : (TransportCoordinator ? TransportCoordinator->ContactYawToleranceDeg : 3.f);
    const float CurrentGoalDistance = FVector::Dist2D(GetActorLocation(), FactoryServiceGoal.GetValue());
    const float CurrentGoalAngle = FMath::Abs(FMath::FindDeltaAngleDegrees(GetActorRotation().Yaw, FactoryServiceHeading.GetValue()));
    if (CurrentGoalDistance <= ArrivalDistance && CurrentGoalAngle <= ArrivalYaw)
    { const bool Unload = bServiceUnload; StopNavigation(); if (Unload) BeginTransportUnload(INDEX_NONE); else NavigationStatus=TEXT("충전 접점 정렬 완료"); return; }
    if (DockingRoute.IsEmpty() && FMath::Abs(CurrentForwardSpeedCmPerSec) > 1.f) { NavigationStatus=TEXT("충전 도킹 경로 준비: 정차 중"); return; }
    if (DockingRoute.IsEmpty() && !PlanDockingRoute()) { StopNavigation(); NavigationStatus=TEXT("충전 도킹 중단: 차량 회전 반경으로 통과할 정렬 경로가 없음"); return; }
    const float Direction=DockingRoute[DockingRouteIndex].Direction;
    int32 End=DockingRouteIndex;
    while (End+1<DockingRoute.Num() && DockingRoute[End+1].Direction==Direction) ++End;
    int32 Nearest=DockingRouteIndex; float Best=BIG_NUMBER;
    for (int32 I=DockingRouteIndex; I<=FMath::Min(End,DockingRouteIndex+10); ++I)
    {
        const float Cost=FVector::DistSquared2D(GetActorLocation(),DockingRoute[I].Position)+FMath::Square(FMath::FindDeltaAngleDegrees(GetActorRotation().Yaw,DockingRoute[I].Yaw)*2.f);
        if (Cost<Best) { Best=Cost; Nearest=I; }
    }
    DockingRouteIndex=Nearest;
    const float EndDistance=FVector::Dist2D(GetActorLocation(),DockingRoute[End].Position);
    if (End<DockingRoute.Num()-1 && End-DockingRouteIndex<3 && EndDistance<5.f)
    {
        if (FMath::Abs(CurrentForwardSpeedCmPerSec) >= .5f) { NavigationStatus=TEXT("충전 도킹: 정차 후 전후진 전환"); return; }
        DockingRouteIndex=End+1; DockingProgressTime=GetWorld()->GetTimeSeconds(); return;
    }
    const float GoalDistance=FVector::Dist2D(GetActorLocation(),FactoryServiceGoal.GetValue());
    const float GoalAngle=FMath::Abs(FMath::FindDeltaAngleDegrees(GetActorRotation().Yaw,FactoryServiceHeading.GetValue()));
    if (End==DockingRoute.Num()-1 && GoalDistance<=ArrivalDistance && GoalAngle<=ArrivalYaw)
    { const bool Unload = bServiceUnload; StopNavigation(); if (Unload) BeginTransportUnload(INDEX_NONE); else NavigationStatus=TEXT("충전 접점 정렬 완료"); return; }
    if (FVector::Dist2D(DockingProgressPosition,GetActorLocation())>5.f) { DockingProgressPosition=GetActorLocation(); DockingProgressTime=GetWorld()->GetTimeSeconds(); }
    if (GetWorld()->GetTimeSeconds()-DockingProgressTime>10.f)
    { StopNavigation(); NavigationStatus=TEXT("충전 도킹 중단: 정렬 경로 추종 진행 없음"); return; }
    const bool Final=DockingRoute[DockingRouteIndex].bFinal;
    const float LookDistance=Final ? FMath::Clamp(GoalDistance*.4f,8.f,70.f) : 45.f;
    int32 TargetIndex=DockingRouteIndex; float Travel=0;
    while (TargetIndex<End && Travel<LookDistance) { Travel+=FVector::Dist2D(DockingRoute[TargetIndex].Position,DockingRoute[TargetIndex+1].Position); ++TargetIndex; }
    const FVector Offset=DockingRoute[TargetIndex].Position-GetActorLocation();
    const float MotionYaw=FMath::DegreesToRadians(GetActorRotation().Yaw)+(Direction<0 ? UE_PI : 0.f);
    const float LocalY=-FMath::Sin(MotionYaw)*Offset.X+FMath::Cos(MotionYaw)*Offset.Y;
    const float LengthSquared=FMath::Max(1.f,Offset.SizeSquared2D());
    const float Curvature=2.f*LocalY/LengthSquared;
    const float MaxAngle=FMath::Atan(Dimensions.WheelbaseCm/FMath::Max(1.f,Motion.AutoFrontTurningRadiusCm));
    const float Steering=FMath::Clamp(FMath::Atan(Dimensions.WheelbaseCm*Curvature/Direction)/MaxAngle,-1.f,1.f);
    float Speed=Direction<0 ? 35.f : 45.f;
    if (Final) Speed=GoalDistance<8 ? 2.f : GoalDistance<30 ? 8.f : GoalDistance<100 ? 25.f : 60.f;
    if (End<DockingRoute.Num()-1) Speed=FMath::Min(Speed,FMath::Max(.5f,EndDistance*.7f));
    if (Final) Speed=FMath::Min(Speed,FMath::Max(.25f,GoalDistance*.7f));
    const float SignedSpeed=Speed*Direction;
    const float YawRate=SignedSpeed/Dimensions.WheelbaseCm*FMath::Tan(Steering*MaxAngle);
    for (int I=1; I<=4; ++I)
        if (!IsDockingPoseClear(GetActorLocation()+GetActorForwardVector()*SignedSpeed*Dt*(I/4.f),GetActorRotation().Yaw+FMath::RadiansToDegrees(YawRate)*Dt*(I/4.f)))
        { StopNavigation(); NavigationStatus=TEXT("충전 도킹 중단: 정렬 경로에 장애물 감지"); return; }
    DriveInput=SignedSpeed/FMath::Max(1.f,Direction>0 ? Motion.ForwardSpeedCmPerSec : Motion.ReverseSpeedCmPerSec);
    SteerInput=Steering;
    NavigationStatus=FString::Printf(TEXT("접근 정렬 %s: %.0fcm/s · 위치 %.1fcm / 방향 %.1f도"),Direction<0 ? TEXT("후진 정렬") : Final ? TEXT("직선 진입") : TEXT("회전 정렬"),Speed,GoalDistance,GoalAngle);
}
