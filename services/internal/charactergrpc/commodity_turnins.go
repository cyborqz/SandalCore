// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.

package charactergrpc

import (
	"context"
	"time"

	"google.golang.org/grpc/codes"
	"google.golang.org/grpc/status"

	characterv1 "aocrop/services/gen/aoc/character/v1"
	"aocrop/services/internal/character"
)

// CommodityTurnInStore is the optional part of character.Store that keeps per-node commodity crate turn-in counts (migration 0044).
type CommodityTurnInStore interface {
	GetCommodityTurnIns(ctx context.Context, windowDays int32, nodeGUID int64, now time.Time) ([]character.CommodityTurnInCount, error)
	RecordCommodityTurnIn(ctx context.Context, nodeGUID, itemRecordID int64, delta int32, recordedAt time.Time, windowDays int32) (int32, error)
}

var _ CommodityTurnInStore = (*character.Store)(nil)

func (s *Server) GetCommodityTurnIns(ctx context.Context, req *characterv1.GetCommodityTurnInsRequest) (*characterv1.GetCommodityTurnInsResponse, error) {
	store, ok := s.store.(CommodityTurnInStore)
	if !ok {
		return nil, status.Error(codes.Unimplemented, "this character store does not track commodity turn-ins")
	}
	counts, err := store.GetCommodityTurnIns(ctx, req.GetWindowDays(), req.GetNodeGuid(), time.Now().UTC())
	if err != nil {
		return nil, toStatus(ctx, err)
	}
	out := make([]*characterv1.CommodityTurnInCount, 0, len(counts))
	for _, c := range counts {
		out = append(out, &characterv1.CommodityTurnInCount{
			NodeGuid:     c.NodeGUID,
			ItemRecordId: c.ItemRecordID,
			Count:        c.Count,
		})
	}
	return &characterv1.GetCommodityTurnInsResponse{Counts: out}, nil
}

func (s *Server) RecordCommodityTurnIn(ctx context.Context, req *characterv1.RecordCommodityTurnInRequest) (*characterv1.RecordCommodityTurnInResponse, error) {
	store, ok := s.store.(CommodityTurnInStore)
	if !ok {
		return nil, status.Error(codes.Unimplemented, "this character store does not track commodity turn-ins")
	}
	recordedAt := time.Now().UTC()
	if ms := req.GetRecordedAtMs(); ms > 0 {
		recordedAt = time.UnixMilli(ms).UTC()
	} else if ms < 0 {
		return nil, status.Error(codes.InvalidArgument, "recorded_at_ms cannot be negative")
	}
	total, err := store.RecordCommodityTurnIn(ctx, req.GetNodeGuid(), req.GetItemRecordId(), req.GetDelta(), recordedAt, req.GetWindowDays())
	if err != nil {
		return nil, toStatus(ctx, err)
	}
	return &characterv1.RecordCommodityTurnInResponse{TotalCount: total}, nil
}
