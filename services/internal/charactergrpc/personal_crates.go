// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.

package charactergrpc

import (
	"context"
	"fmt"
	"time"

	"google.golang.org/grpc/codes"
	"google.golang.org/grpc/status"

	characterv1 "aocrop/services/gen/aoc/character/v1"
	"aocrop/services/internal/character"
)

func toProtoPersonalCrateContents(list []character.PersonalCrateContent) []*characterv1.PersonalCrateContent {
	if len(list) == 0 {
		return nil
	}
	out := make([]*characterv1.PersonalCrateContent, 0, len(list))
	for _, c := range list {
		out = append(out, &characterv1.PersonalCrateContent{
			Slot:         c.Slot,
			DestX:        c.DestX,
			DestY:        c.DestY,
			ItemRecordId: c.ItemRecordID,
			InstanceGuid: c.InstanceGUID,
			Quantity:     c.Quantity,
			Quality:      c.Quality,
			Durability:   c.Durability,
			CreatedAtMs:  unixMilli(c.CreatedAt),
			OriginNodeId: c.OriginNodeID,
			CustomData:   toProtoCustomData(c.CustomData),
		})
	}
	return out
}

func fromProtoPersonalCrateContents(in []*characterv1.PersonalCrateContent) ([]character.PersonalCrateContent, error) {
	out := make([]character.PersonalCrateContent, 0, len(in))
	for i, p := range in {
		cd, err := fromProtoCustomData(p.GetCustomData())
		if err != nil {
			return nil, fmt.Errorf("contents[%d]: %w", i, err)
		}
		out = append(out, character.PersonalCrateContent{
			Slot:         p.GetSlot(),
			DestX:        p.GetDestX(),
			DestY:        p.GetDestY(),
			ItemRecordID: p.GetItemRecordId(),
			InstanceGUID: p.GetInstanceGuid(),
			Quantity:     p.GetQuantity(),
			Quality:      p.GetQuality(),
			Durability:   p.GetDurability(),
			CreatedAt:    time.UnixMilli(p.GetCreatedAtMs()).UTC(),
			OriginNodeID: p.GetOriginNodeId(),
			CustomData:   cd,
		})
	}
	return out, nil
}

func worldCrateCrackOutcomeOf(o character.WorldCrateCrackOutcome) characterv1.WorldCrateCrackOutcome {
	switch o {
	case character.WorldCrateCrackOK:
		return characterv1.WorldCrateCrackOutcome_WORLD_CRATE_CRACK_OUTCOME_OK
	case character.WorldCrateCrackNotFound:
		return characterv1.WorldCrateCrackOutcome_WORLD_CRATE_CRACK_OUTCOME_NOT_FOUND
	case character.WorldCrateCrackLockedToDropper:
		return characterv1.WorldCrateCrackOutcome_WORLD_CRATE_CRACK_OUTCOME_LOCKED_TO_DROPPER
	case character.WorldCrateCrackExpired:
		return characterv1.WorldCrateCrackOutcome_WORLD_CRATE_CRACK_OUTCOME_EXPIRED
	}
	return characterv1.WorldCrateCrackOutcome_WORLD_CRATE_CRACK_OUTCOME_UNSPECIFIED
}

// FetchPersonalCrate returns all packed stacks inside a personal storage crate ordered by slot.
func (s *Server) FetchPersonalCrate(ctx context.Context, r *characterv1.FetchPersonalCrateRequest) (*characterv1.FetchPersonalCrateResponse, error) {
	ps, ok := s.store.(PersonalCrateStore)
	if !ok {
		return nil, status.Error(codes.Unimplemented, "this character store keeps no personal crates")
	}
	contents, err := ps.FetchPersonalCrate(ctx, r.GetCrateGuid())
	if err != nil {
		return nil, toStatus(ctx, err)
	}
	return &characterv1.FetchPersonalCrateResponse{
		Contents: toProtoPersonalCrateContents(contents),
	}, nil
}

// PackPersonalCrate atomically writes the character's post-pack inventory/warehouse and packed contents.
func (s *Server) PackPersonalCrate(ctx context.Context, r *characterv1.PackPersonalCrateRequest) (*characterv1.PackPersonalCrateResponse, error) {
	ps, ok := s.store.(PersonalCrateStore)
	if !ok {
		return nil, status.Error(codes.Unimplemented, "this character store keeps no personal crates")
	}
	if r.GetInventory() == nil {
		return nil, status.Error(codes.InvalidArgument, "post-pack inventory is required")
	}
	bags, err := claimBagsOf(r.GetInventory())
	if err != nil {
		return nil, err
	}
	contents, err := fromProtoPersonalCrateContents(r.GetContents())
	if err != nil {
		return nil, status.Error(codes.InvalidArgument, err.Error())
	}
	res, err := ps.PackPersonalCrate(ctx, character.PackPersonalCrateRequest{
		CharacterID: r.GetCharacterId(),
		CrateGUID:   r.GetCrateGuid(),
		Contents:    contents,
		Bags:        bags,
	})
	if err != nil {
		return nil, toStatus(ctx, err)
	}
	return &characterv1.PackPersonalCrateResponse{Replayed: res.Replayed}, nil
}

// UnpackPersonalCrate atomically deletes a packed personal crate's contents and persists post-unpack bags.
func (s *Server) UnpackPersonalCrate(ctx context.Context, r *characterv1.UnpackPersonalCrateRequest) (*characterv1.UnpackPersonalCrateResponse, error) {
	ps, ok := s.store.(PersonalCrateStore)
	if !ok {
		return nil, status.Error(codes.Unimplemented, "this character store keeps no personal crates")
	}
	if r.GetInventory() == nil {
		return nil, status.Error(codes.InvalidArgument, "post-unpack inventory is required")
	}
	bags, err := claimBagsOf(r.GetInventory())
	if err != nil {
		return nil, err
	}
	res, err := ps.UnpackPersonalCrate(ctx, character.UnpackPersonalCrateRequest{
		CharacterID: r.GetCharacterId(),
		CrateGUID:   r.GetCrateGuid(),
		Bags:        bags,
	})
	if err != nil {
		return nil, toStatus(ctx, err)
	}
	return &characterv1.UnpackPersonalCrateResponse{
		Replayed: res.Replayed,
		Contents: toProtoPersonalCrateContents(res.Contents),
	}, nil
}

// CrackWorldCrate atomically locks and removes a ground crate and any personal crate contents in one transaction.
func (s *Server) CrackWorldCrate(ctx context.Context, r *characterv1.CrackWorldCrateRequest) (*characterv1.CrackWorldCrateResponse, error) {
	ps, ok := s.store.(PersonalCrateStore)
	if !ok {
		return nil, status.Error(codes.Unimplemented, "this character store keeps no personal crates")
	}
	res, err := ps.CrackWorldCrate(ctx, r.GetCrateGuid(), r.GetNowMs())
	if err != nil {
		return nil, toStatus(ctx, err)
	}
	out := &characterv1.CrackWorldCrateResponse{
		Outcome: worldCrateCrackOutcomeOf(res.Outcome),
	}
	if res.Outcome == character.WorldCrateCrackOK {
		out.Crate = toProtoWorldCrate(res.Crate)
		out.Contents = toProtoPersonalCrateContents(res.Contents)
	}
	return out, nil
}
