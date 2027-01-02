CREATE TABLE league (pilot TEXT NOT NULL, board INTEGER NOT NULL, nick TEXT NOT NULL, bill INTEGER NOT NULL, details TEXT NOT NULL, PRIMARY KEY(pilot,board));
CREATE INDEX league_best ON league(board,bill DESC,pilot);

CREATE TABLE briefs(pilot TEXT PRIMARY KEY NOT NULL,brief TEXT NOT NULL);
