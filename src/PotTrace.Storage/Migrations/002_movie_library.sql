CREATE TABLE LibraryGroup(
    GroupId TEXT PRIMARY KEY,
    DisplayName TEXT,
    PrimaryId TEXT,
    Kind INTEGER NOT NULL DEFAULT 0
);
ALTER TABLE SourceGroup ADD COLUMN OriginalName TEXT NOT NULL DEFAULT '';
ALTER TABLE SourceGroup ADD COLUMN Fingerprint TEXT;
CREATE INDEX IX_SourceGroup_Group ON SourceGroup(GroupId, SourceId);
CREATE INDEX IX_Segment_Session ON Segment(SessionId);
CREATE INDEX IX_Session_ValidDate ON Session(OpenedDate, SourceId) WHERE Valid=1;
INSERT OR IGNORE INTO SourceGroup(SourceId,GroupId) SELECT Id,MovieKey FROM MediaSource;
UPDATE SourceGroup SET OriginalName=(SELECT original_name(Path) FROM MediaSource m WHERE m.Id=SourceId);
INSERT INTO LibraryGroup(GroupId,PrimaryId)
SELECT GroupId,SourceId FROM (
    SELECT sg.GroupId,sg.SourceId,row_number() OVER (
        PARTITION BY sg.GroupId ORDER BY (sg.OriginalName=m.Name) DESC,src.rowid
    ) AS preference
    FROM SourceGroup sg JOIN MediaSource src ON src.Id=sg.SourceId LEFT JOIN Movie m ON m.MovieKey=sg.GroupId
) WHERE preference=1;
-- Only explicit moves establish a path rule. New versions inherit display membership,
-- while their fingerprints start empty until that particular version is verified.
CREATE TABLE SourcePathRule(PathKey TEXT PRIMARY KEY,GroupId TEXT NOT NULL REFERENCES LibraryGroup(GroupId));
INSERT OR REPLACE INTO SourcePathRule
SELECT path_key(src.Path),sg.GroupId FROM MediaSource src JOIN SourceGroup sg ON src.Id=sg.SourceId
WHERE sg.GroupId<>src.MovieKey ORDER BY src.rowid;
CREATE TABLE SourceHistory(
    Step INTEGER PRIMARY KEY,
    SourceId TEXT NOT NULL REFERENCES SourceGroup(SourceId),
    PreviousGroup TEXT NOT NULL REFERENCES LibraryGroup(GroupId)
);
CREATE INDEX IX_SourceHistory_Source ON SourceHistory(SourceId,Step);
CREATE VIEW LibraryMovie AS
SELECT g.GroupId,coalesce(g.DisplayName,p.OriginalName) DisplayName,p.SourceId PrimaryId
FROM LibraryGroup g JOIN SourceGroup p ON p.SourceId=coalesce(
    (SELECT v.SourceId FROM SourceGroup v WHERE v.SourceId=g.PrimaryId AND v.GroupId=g.GroupId),
    (SELECT v.SourceId FROM SourceGroup v WHERE v.GroupId=g.GroupId ORDER BY v.SourceId LIMIT 1)
);
INSERT INTO SchemaVersion VALUES(2);
