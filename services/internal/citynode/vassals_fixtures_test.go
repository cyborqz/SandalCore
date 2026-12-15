// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.

package citynode_test

// The levels and lords of the 46 city nodes in the three states the retail game showed, in the order it showed them.  Nodes
// that are not listed are Wilderness with no lord.  Only the nodes' own names, their levels and their lords are here.

type retailNode struct {
	name  string
	level int
	lord  string
}

var retailA = []retailNode{
	{"Joeva", 4, ""},
	{"Kal Torhum", 4, ""},
	{"Miraleth", 4, ""},
	{"New Aela", 4, ""},
	{"Winstead", 4, ""},
	{"Aithanahr", 3, "Miraleth"},
	{"Dhurgrum", 3, "Kal Torhum"},
	{"Halcyon", 3, "Joeva"},
	{"Mythbreak", 3, "New Aela"},
	{"Seahook", 3, "Joeva"},
	{"Sunhaven", 3, "Miraleth"},
	{"Tangled Post", 3, "New Aela"},
	{"Vexhelm", 3, "Kal Torhum"},
	{"Vhalgadim", 3, ""},
	{"Wildport", 3, ""},
	{"Arisalon", 2, "Tangled Post"},
	{"Azmaran", 2, "Sunhaven"},
	{"Djinna", 2, "Aithanahr"},
	{"Duunhold", 2, "Vexhelm"},
	{"Hecribba", 2, "Wildport"},
	{"Korrin", 2, "Seahook"},
	{"Shorefoot", 2, ""},
	{"Squall's End", 2, ""},
	{"Windansea", 2, "Halcyon"},
	{"Brinebarrel", 1, "Dhurgrum"},
	{"Vinebreach", 1, "Mythbreak"},
}

var retailB = []retailNode{
	{"Joeva", 4, ""},
	{"Miraleth", 4, ""},
	{"New Aela", 4, ""},
	{"Vhalgadim", 4, ""},
	{"Winstead", 4, ""},
	{"Aithanahr", 3, "Miraleth"},
	{"Brinebarrel", 3, ""},
	{"Dhurgrum", 3, "Vhalgadim"},
	{"Halcyon", 3, "Joeva"},
	{"Kal Torhum", 3, "Vhalgadim"},
	{"Seahook", 3, "Joeva"},
	{"Sunhaven", 3, "Miraleth"},
	{"Tangled Post", 3, "New Aela"},
	{"Wildport", 3, ""},
	{"Arisalon", 2, "New Aela"},
	{"Azmaran", 2, "Sunhaven"},
	{"Djinna", 2, "Aithanahr"},
	{"Duunhold", 2, "Dhurgrum"},
	{"Korrin", 2, "Seahook"},
	{"Mythbreak", 2, "New Aela"},
	{"Shorefoot", 2, "Brinebarrel"},
	{"Squall's End", 2, ""},
	{"Vexhelm", 2, "Kal Torhum"},
	{"Windansea", 2, "Halcyon"},
	{"Hecribba", 1, "Wildport"},
	{"Vinebreach", 1, "Tangled Post"},
}

var retailC = []retailNode{
	{"Joeva", 4, ""},
	{"Kal Torhum", 4, ""},
	{"Miraleth", 4, ""},
	{"New Aela", 4, ""},
	{"Winstead", 4, ""},
	{"Aithanahr", 3, "Miraleth"},
	{"Dhurgrum", 3, ""},
	{"Duunhold", 3, "Kal Torhum"},
	{"Halcyon", 3, "Joeva"},
	{"Mythbreak", 3, "New Aela"},
	{"Seahook", 3, "Joeva"},
	{"Sunhaven", 3, "Miraleth"},
	{"Tangled Post", 3, "New Aela"},
	{"Vexhelm", 3, "Kal Torhum"},
	{"Vhalgadim", 3, ""},
	{"Wildport", 3, ""},
	{"Arisalon", 2, "Mythbreak"},
	{"Azmaran", 2, "Aithanahr"},
	{"Brinebarrel", 2, "Duunhold"},
	{"Djinna", 2, "Sunhaven"},
	{"Hecribba", 2, "Wildport"},
	{"Korrin", 2, "Seahook"},
	{"Shorefoot", 2, "Vexhelm"},
	{"Squall's End", 2, ""},
	{"Windansea", 2, "Halcyon"},
	{"Vinebreach", 1, "Tangled Post"},
}
