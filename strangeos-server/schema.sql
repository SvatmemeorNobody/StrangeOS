-- ============================================================
-- StrangeOS server schema
-- ============================================================

DROP TABLE IF EXISTS package_files;
DROP TABLE IF EXISTS packages;
DROP TABLE IF EXISTS comment_votes;
DROP TABLE IF EXISTS comments;
DROP TABLE IF EXISTS votes;
DROP TABLE IF EXISTS options;
DROP TABLE IF EXISTS polls;
DROP TABLE IF EXISTS messages;
DROP TABLE IF EXISTS conv_members;
DROP TABLE IF EXISTS conversations;
DROP TABLE IF EXISTS docs;
DROP TABLE IF EXISTS cooldowns;
DROP TABLE IF EXISTS device_links;
DROP TABLE IF EXISTS sessions;
DROP TABLE IF EXISTS invite_uses;
DROP TABLE IF EXISTS invite_links;
DROP TABLE IF EXISTS user_providers;
DROP TABLE IF EXISTS users;
DROP TABLE IF EXISTS config;

CREATE TABLE users (
    id            INTEGER PRIMARY KEY AUTOINCREMENT,
    hash_sha      TEXT UNIQUE NOT NULL,
    display_name  TEXT UNIQUE NOT NULL,
    tier          INTEGER NOT NULL DEFAULT 0,
    verified      INTEGER NOT NULL DEFAULT 0,
    flagged       INTEGER NOT NULL DEFAULT 0,
    swid_hash     TEXT,
    created_ip    TEXT,
    post_count    INTEGER NOT NULL DEFAULT 0,
    reply_count   INTEGER NOT NULL DEFAULT 0,
    created_at    INTEGER,
    last_seen     INTEGER,
    state         TEXT DEFAULT 'active',
    password_hash TEXT,
    password_salt TEXT,
    is_bot        INTEGER DEFAULT 0,
    bot_owner_id  INTEGER,
    bot_token     TEXT
);

CREATE INDEX idx_users_hash      ON users(hash_sha);
CREATE INDEX idx_users_name      ON users(display_name);
CREATE INDEX idx_users_swid      ON users(swid_hash);
CREATE INDEX idx_users_bot_token ON users(bot_token);
CREATE INDEX idx_users_bot_owner ON users(bot_owner_id);

CREATE TABLE user_providers (
    user_id     INTEGER NOT NULL,
    provider    TEXT NOT NULL,
    provider_id TEXT NOT NULL,
    username    TEXT,
    email       TEXT,
    linked_at   INTEGER,
    PRIMARY KEY (user_id, provider),
    UNIQUE(provider, provider_id)
);

CREATE INDEX idx_providers_email ON user_providers(email);

CREATE TABLE sessions (
    token      TEXT PRIMARY KEY,
    user_id    INTEGER NOT NULL,
    created_at INTEGER,
    expires_at INTEGER,
    last_used  INTEGER,
    user_agent TEXT
);

CREATE INDEX idx_sessions_user    ON sessions(user_id);
CREATE INDEX idx_sessions_expires ON sessions(expires_at);

CREATE TABLE invite_links (
    token      TEXT PRIMARY KEY,
    short_code TEXT UNIQUE,
    created_by INTEGER NOT NULL,
    created_at INTEGER,
    expires_at INTEGER,
    max_uses   INTEGER NOT NULL,
    used_count INTEGER NOT NULL DEFAULT 0,
    revoked    INTEGER NOT NULL DEFAULT 0,
    note       TEXT
);

CREATE TABLE invite_uses (
    token   TEXT NOT NULL,
    user_id INTEGER NOT NULL,
    used_at INTEGER,
    PRIMARY KEY (token, user_id)
);

CREATE TABLE polls (
    id            INTEGER PRIMARY KEY AUTOINCREMENT,
    author_id     INTEGER NOT NULL,
    kind          INTEGER NOT NULL,           -- 0 official poll, 1 community poll,
                                              -- 2 official post, 3 community post
    question      TEXT NOT NULL,
    notes_enabled INTEGER DEFAULT 1,
    note_limit    INTEGER DEFAULT 30,
    comment_limit INTEGER DEFAULT 100,
    status        TEXT DEFAULT 'active',
    created_at    INTEGER,
    expires_at    INTEGER,
    expires_from  INTEGER,
    created_ip    TEXT
);

CREATE INDEX idx_polls_kind   ON polls(kind, created_at DESC);
CREATE INDEX idx_polls_author ON polls(author_id);
CREATE INDEX idx_polls_status ON polls(status, expires_from);

CREATE TABLE options (
    id         INTEGER PRIMARY KEY AUTOINCREMENT,
    poll_id    INTEGER NOT NULL,
    label      TEXT NOT NULL,
    position   INTEGER DEFAULT 0,
    vote_count INTEGER DEFAULT 0
);

CREATE INDEX idx_options_poll ON options(poll_id, position);

CREATE TABLE votes (
    id         INTEGER PRIMARY KEY AUTOINCREMENT,
    poll_id    INTEGER NOT NULL,
    option_id  INTEGER NOT NULL,
    author_id  INTEGER NOT NULL,
    note       TEXT,
    note_words INTEGER DEFAULT 0,
    created_at INTEGER,
    UNIQUE(poll_id, author_id)
);

CREATE INDEX idx_votes_poll ON votes(poll_id);

CREATE TABLE comments (
    id           INTEGER PRIMARY KEY AUTOINCREMENT,
    post_id      INTEGER NOT NULL,
    parent_id    INTEGER,
    depth        INTEGER DEFAULT 0,
    author_id    INTEGER NOT NULL,
    body         TEXT NOT NULL,
    word_count   INTEGER DEFAULT 0,
    score        INTEGER DEFAULT 0,
    status       TEXT DEFAULT 'active',
    expires_from INTEGER,
    created_at   INTEGER
);

CREATE INDEX idx_comments_post   ON comments(post_id, parent_id, created_at DESC);
CREATE INDEX idx_comments_author ON comments(author_id);

CREATE TABLE comment_votes (
    comment_id INTEGER NOT NULL,
    author_id  INTEGER NOT NULL,
    value      INTEGER NOT NULL,
    PRIMARY KEY (comment_id, author_id)
);

CREATE TABLE conversations (
    id          INTEGER PRIMARY KEY AUTOINCREMENT,
    kind        INTEGER NOT NULL,           -- 0 direct, 1 group, 2 channel
    name        TEXT,
    description TEXT,
    is_public   INTEGER DEFAULT 0,
    created_by  INTEGER,
    created_at  INTEGER
);

CREATE TABLE conv_members (
    conv_id      INTEGER NOT NULL,
    user_id      INTEGER NOT NULL,
    joined_at    INTEGER,
    last_read    INTEGER DEFAULT 0,
    typing_until INTEGER DEFAULT 0,
    PRIMARY KEY (conv_id, user_id)
);

CREATE INDEX idx_members_user ON conv_members(user_id);

CREATE TABLE messages (
    id           INTEGER PRIMARY KEY AUTOINCREMENT,
    conv_id      INTEGER NOT NULL,
    from_id      INTEGER NOT NULL,
    uuid         TEXT UNIQUE,
    body         TEXT,
    box          TEXT,
    doc_id       INTEGER,
    delivered_at INTEGER,
    created_at   INTEGER
);

CREATE INDEX idx_messages_conv ON messages(conv_id, id DESC);
CREATE INDEX idx_messages_uuid ON messages(uuid);

CREATE TABLE docs (
    id          INTEGER PRIMARY KEY AUTOINCREMENT,
    name        TEXT NOT NULL,
    size        INTEGER NOT NULL,
    data        BLOB NOT NULL,
    mime        TEXT,
    uploaded_by INTEGER,
    uploaded_at INTEGER
);

CREATE TABLE cooldowns (
    key     TEXT PRIMARY KEY,
    last_at INTEGER NOT NULL,
    count   INTEGER DEFAULT 1
);

CREATE TABLE device_links (
    device_code    TEXT PRIMARY KEY,
    user_code      TEXT UNIQUE,
    provider       TEXT,
    provider_id    TEXT,
    provider_name  TEXT,
    provider_email TEXT,
    status         TEXT DEFAULT 'pending',
    created_at     INTEGER,
    expires_at     INTEGER
);

CREATE INDEX idx_device_status ON device_links(status, expires_at);

CREATE TABLE config (
    key   TEXT PRIMARY KEY,
    value TEXT
);

INSERT INTO config (key, value) VALUES ('max_users', '100');
INSERT INTO config (key, value) VALUES ('version',   '1');
-- ============================================================
-- CALLS (tier 1+, chunked VP9 streaming, no WebRTC)
-- ============================================================

DROP TABLE IF EXISTS call_chunks;
DROP TABLE IF EXISTS call_participants;
DROP TABLE IF EXISTS calls;

CREATE TABLE calls (
    id          INTEGER PRIMARY KEY AUTOINCREMENT,
    conv_id     INTEGER,                    -- optional: tie to a conversation
    started_by  INTEGER NOT NULL,
    started_at  INTEGER,
    ended_at    INTEGER,
    status      TEXT DEFAULT 'active'       -- active, ended
);

CREATE INDEX idx_calls_status ON calls(status, started_at DESC);
CREATE INDEX idx_calls_conv   ON calls(conv_id);

CREATE TABLE call_participants (
    call_id     INTEGER NOT NULL,
    user_id     INTEGER NOT NULL,
    joined_at   INTEGER,
    last_seen   INTEGER,
    muted       INTEGER DEFAULT 0,
    video_on    INTEGER DEFAULT 1,
    PRIMARY KEY (call_id, user_id)
);

CREATE INDEX idx_call_parts_user ON call_participants(user_id);

CREATE TABLE call_chunks (
    id          INTEGER PRIMARY KEY AUTOINCREMENT,
    call_id     INTEGER NOT NULL,
    from_id     INTEGER NOT NULL,
    seq         INTEGER NOT NULL,
    kind        TEXT NOT NULL,              -- 'v' video, 'a' audio, 'k' keyframe
    data        BLOB NOT NULL,
    created_at  INTEGER NOT NULL
);

CREATE INDEX idx_chunks_pull ON call_chunks(call_id, id);
CREATE INDEX idx_chunks_sender ON call_chunks(call_id, from_id, seq);

-- auto-cleanup marker: chunks older than 30s get deleted opportunistically
CREATE INDEX idx_chunks_age ON call_chunks(created_at);
