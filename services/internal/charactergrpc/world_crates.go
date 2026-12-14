// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.

package charactergrpc

import (
	"context"

	"google.golang.org/grpc/codes"
	"google.golang.org/grpc/status"

	characterv1 "aocrop/services/gen/aoc/character/v1"
	"aocrop/services/internal/character"
)

func toProtoWorldCrate(c character.WorldCrate) *characterv1.WorldCrate {
	return &characterv1.WorldCrate{
		CrateGuid:          c.CrateGUID,
		ItemRecordId:       c.ItemRecordID,
		CrateRecordId:      c.CrateRecordID,
		Quality:            c.Quality,
		Durability:         c.Durability,
		CreatedAtMs:        c.CreatedAtMs,
		OriginNodeId:       c.OriginNodeID,
		DropperCharacterId: c.DropperCharacterID,
		DropperGuid:        c.DropperGUID,
		X:                  c.X,
		Y:                  c.Y,
		Z:                  c.Z,
		Yaw:                c.Yaw,
		DroppedAtMs:        c.DroppedAtMs,
		PublicAtMs:         c.PublicAtMs,
		ExpiresAtMs:        c.ExpiresAtMs,
		CustomData:         toProtoCustomData(c.CustomData),
	}
}

func fromProtoWorldCrate(p *characterv1.WorldCrate) (character.WorldCrate, error) {
	cd, err := fromProtoCustomData(p.GetCustomData())
	if err != nil {
		return character.WorldCrate{}, err
	}
	return character.WorldCrate{
		CrateGUID:          p.GetCrateGuid(),
		ItemRecordID:       p.GetItemRecordId(),
		CrateRecordID:      p.GetCrateRecordId(),
		Quality:            p.GetQuality(),
		Durability:         p.GetDurability(),
		CreatedAtMs:        p.GetCreatedAtMs(),
		OriginNodeID:       p.GetOriginNodeId(),
		DropperCharacterID: p.GetDropperCharacterId(),
		DropperGUID:        p.GetDropperGuid(),
		X:                  p.GetX(),
		Y:                  p.GetY(),
		Z:                  p.GetZ(),
		Yaw:                p.GetYaw(),
		DroppedAtMs:        p.GetDroppedAtMs(),
		PublicAtMs:         p.GetPublicAtMs(),
		ExpiresAtMs:        p.GetExpiresAtMs(),
		CustomData:         cd,
	}, nil
}

func worldCratePickupOutcomeOf(o character.WorldCratePickupOutcome) characterv1.WorldCratePickupOutcome {
	switch o {
	case character.WorldCratePickupOK:
		return characterv1.WorldCratePickupOutcome_WORLD_CRATE_PICKUP_OUTCOME_OK
	case character.WorldCratePickupNotFound:
		return characterv1.WorldCratePickupOutcome_WORLD_CRATE_PICKUP_OUTCOME_NOT_FOUND
	case character.WorldCratePickupLockedToDropper:
		return characterv1.WorldCratePickupOutcome_WORLD_CRATE_PICKUP_OUTCOME_LOCKED_TO_DROPPER
	case character.WorldCratePickupExpired:
		return characterv1.WorldCratePickupOutcome_WORLD_CRATE_PICKUP_OUTCOME_EXPIRED
	case character.WorldCratePickupConflict:
		return characterv1.WorldCratePickupOutcome_WORLD_CRATE_PICKUP_OUTCOME_CONFLICT
	}
	return characterv1.WorldCratePickupOutcome_WORLD_CRATE_PICKUP_OUTCOME_UNSPECIFIED
}

// DropWorldCrate persists a dropped ground crate and the dropper's updated inventory in one transaction.
func (s *Server) DropWorldCrate(ctx context.Context, r *characterv1.DropWorldCrateRequest) (*characterv1.DropWorldCrateResponse, error) {
	ws, ok := s.store.(WorldCrateStore)
	if !ok {
		return nil, status.Error(codes.Unimplemented, "this character store keeps no world crates")
	}
	if r.GetCrate() == nil {
		return nil, status.Error(codes.InvalidArgument, "crate metadata is required")
	}
	if r.GetInventory() == nil {
		return nil, status.Error(codes.InvalidArgument, "post-drop inventory is required")
	}
	bags, err := claimBagsOf(r.GetInventory())
	if err != nil {
		return nil, err
	}
	crate, err := fromProtoWorldCrate(r.GetCrate())
	if err != nil {
		return nil, status.Error(codes.InvalidArgument, err.Error())
	}
	res, err := ws.DropWorldCrate(ctx, character.DropWorldCrateRequest{
		CharacterID: r.GetCharacterId(),
		Crate:       crate,
		Bags:        bags,
	})
	if err != nil {
		return nil, toStatus(ctx, err)
	}
	return &characterv1.DropWorldCrateResponse{Replayed: res.Replayed}, nil
}

// PickupWorldCrate locks the picker and ground crate in one transaction, enforces expiry and
// dropper-only lock, deletes the world_crates row, and persists the picker's updated inventory.
func (s *Server) PickupWorldCrate(ctx context.Context, r *characterv1.PickupWorldCrateRequest) (*characterv1.PickupWorldCrateResponse, error) {
	ws, ok := s.store.(WorldCrateStore)
	if !ok {
		return nil, status.Error(codes.Unimplemented, "this character store keeps no world crates")
	}
	if r.GetInventory() == nil {
		return nil, status.Error(codes.InvalidArgument, "post-pickup inventory is required")
	}
	bags, err := claimBagsOf(r.GetInventory())
	if err != nil {
		return nil, err
	}
	res, err := ws.PickupWorldCrate(ctx, character.PickupWorldCrateRequest{
		CharacterID: r.GetCharacterId(),
		CrateGUID:   r.GetCrateGuid(),
		NowMs:       r.GetNowMs(),
		Bags:        bags,
	})
	if err != nil {
		return nil, toStatus(ctx, err)
	}
	out := &characterv1.PickupWorldCrateResponse{
		Outcome: worldCratePickupOutcomeOf(res.Outcome),
	}
	if res.Outcome == character.WorldCratePickupOK {
		out.Crate = toProtoWorldCrate(res.Crate)
	}
	return out, nil
}

// ListWorldCrates prunes expired crates and returns all active ground crates for startup reload.
func (s *Server) ListWorldCrates(ctx context.Context, r *characterv1.ListWorldCratesRequest) (*characterv1.ListWorldCratesResponse, error) {
	ws, ok := s.store.(WorldCrateStore)
	if !ok {
		return nil, status.Error(codes.Unimplemented, "this character store keeps no world crates")
	}
	crates, err := ws.ListWorldCrates(ctx, r.GetNowMs())
	if err != nil {
		return nil, toStatus(ctx, err)
	}
	out := &characterv1.ListWorldCratesResponse{
		Crates: make([]*characterv1.WorldCrate, 0, len(crates)),
	}
	for _, c := range crates {
		out.Crates = append(out.Crates, toProtoWorldCrate(c))
	}
	return out, nil
}

// ExpireWorldCrates deletes expired ground crates and returns their crate_guids.
func (s *Server) ExpireWorldCrates(ctx context.Context, r *characterv1.ExpireWorldCratesRequest) (*characterv1.ExpireWorldCratesResponse, error) {
	ws, ok := s.store.(WorldCrateStore)
	if !ok {
		return nil, status.Error(codes.Unimplemented, "this character store keeps no world crates")
	}
	expired, err := ws.ExpireWorldCrates(ctx, r.GetNowMs())
	if err != nil {
		return nil, toStatus(ctx, err)
	}
	return &characterv1.ExpireWorldCratesResponse{ExpiredCrateGuids: expired}, nil
}
