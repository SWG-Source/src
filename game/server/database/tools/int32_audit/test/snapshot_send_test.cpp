// ======================================================================
//
// snapshot_send_test.cpp
//
// SwgSnapshot with the generated encoders, built from the SwgDatabaseServer
// sources: a value that does not fit its member rejects the whole snapshot
// before anything is sent, and a NULL rank or posture encodes as the
// new-creature default. The creature rows are read from a scratch schema
// inside a transaction that is rolled back. See README.md.
//
// ======================================================================

#include "SwgDatabaseServer/FirstSwgDatabaseServer.h"
#include "SwgDatabaseServer/SwgSnapshot.h"
#include "SwgDatabaseServer/CommoditiesQuery.h"
#include "serverGame/ServerCreatureObjectTemplate.h"
#include "sharedDatabaseInterface/DbServer.h"
#include "sharedDatabaseInterface/DbSession.h"
#include "sharedDatabaseInterface/DbQuery.h"
#include "sharedNetworkMessages/BatchBaselinesMessage.h"
#include "Archive/AutoDeltaPackedMap.h"
#include "serverGame/ServerPlayerObjectTemplate.h"
#include "sharedGame/PlayerQuestData.h"
#include "sharedNetworkMessages/DeltasMessage.h"

#include "TestConnection.h"
#ifdef DBLIBRARY_POSTGRESQL
#include "serverDatabase/ChunkLocator.h"
#include "serverDatabase/ConfigServerDatabase.h"
#include "sharedFoundation/ConfigFile.h"
#include "sharedFoundation/PerThreadData.h"
#include "sharedFoundation/ExitChain.h"
#endif

#include <cstdio>

static int s_failures = 0;
static void check(bool ok, char const *what) { printf("%s: %s\n", ok ? "PASS" : "FAIL", what); if (!ok) ++s_failures; }

class TestSnapshot : public SwgSnapshot
{
public:
	TestSnapshot() : SwgSnapshot(DB::ModeQuery::mode_UPDATE, false) {}
	DBSchema::CreatureObjectBufferRow *creature(NetworkId const &id) { return m_creatureObjectBuffer.findRowByIndex(id); }
	DBSchema::ObjectBufferRow *object(NetworkId const &id) { return m_objectTableBuffer.findRowByIndex(id); }
	DBSchema::PlayerObjectBufferRow *player(NetworkId const &id) { return m_playerObjectBuffer.findRowByIndex(id); }
	size_t steps() const { return m_customStepList.size(); }
	size_t preparedBaselines() const { return m_preparedBaselines.size(); }
	std::vector<unsigned char> encodedBaselines() const
	{
		// Match ServerConnection::send: constructing a message does not pack
		// its AutoVariables into GameNetworkMessage::getByteStream().
		BatchBaselinesMessage const message(m_preparedBaselines);
		Archive::ByteStream bytes;
		message.pack(bytes);
		return std::vector<unsigned char>(bytes.getBuffer(), bytes.getBuffer() + bytes.getSize());
	}
	size_t preparedObjects() const { size_t n = 0; for (size_t i = 0; i < m_preparedObjects.size(); ++i) if (m_preparedObjects[i] != NetworkId::cms_invalid) ++n; return n; }
};

using QuestArchive = Archive::AutoDeltaPackedMap<uint32, PlayerQuestData>;

class QuestDelta : public Archive::AutoDeltaByteStream
{
public:
	explicit QuestDelta(std::string const &value) : m_value(value) {}
	void packDeltas(Archive::ByteStream &target) const override
	{
		Archive::put(target, uint16(1));
		Archive::put(target, uint16(7)); // quests in the player first-parent package
		QuestArchive::pack(target, m_value);
	}
private:
	std::string const &m_value;
};

static void testQuestJournal(unsigned active)
{
	// A journal can hold 1000 entries. Each completed record here needs
	// 13 bytes and each active one needs 38. Exercise the actual generated
	// delta decoder, the four stored columns and the legacy archive reader.
	std::string quests;
	for (unsigned i = 0; i < 1000; ++i)
	{
		quests += std::to_string(2100000000u + i);
		quests += i >= 1000 - active ? " 1234 5678 9007199254740993:" : (i % 5 == 0 ? " 0:" : " 1:");
	}
	TestSnapshot snapshot;
	NetworkId id(770000202);
	QuestDelta delta(quests);
	DeltasMessage message(id, ServerPlayerObjectTemplate::ServerPlayerObjectTemplate_tag, delta,
		DeltasMessage::DELTAS_FIRST_PARENT_CLIENT_SERVER);
	snapshot.handleDeltasMessage(id, message);
	auto const *row = snapshot.player(id);
	check(row != nullptr, "quest delta produced a player row");
	if (!row)
		return;
	std::string stored;
	for (auto const *part : {&row->quests, &row->quests2, &row->quests3, &row->quests4})
		if (part->getValueASCII() != " ")
			stored += part->getValueASCII();
	check(!stored.empty() && stored.size() <= 16000 && stored.back() == ':', "store only complete quest records");
	if (active == 120)
		check(quests.size() == 16000 && stored == quests, "an exact-fit journal keeps its original representation");
	if (active == 125)
		check(quests.size() == 16125 && stored.size() < 16000, "compact rewarded quests only when needed");

	Archive::ByteStream wire;
	QuestArchive::pack(wire, stored);
	Archive::ReadIterator read = wire.begin();
	std::string restored;
	QuestArchive::unpack(read, restored);
	check(restored == quests, "all 1000 quest IDs, rewards and active task data round trip");
}

class SqlQuery : public DB::Query
{
public:
	explicit SqlQuery(std::string const &sql) : m_sql(sql) {}
	virtual void getSQL(std::string &sql) { sql = m_sql; }
	virtual bool bindParameters() { return true; }
	virtual bool bindColumns() { return true; }
	virtual QueryMode getExecutionMode() const { return MODE_DML; }
private:
	std::string m_sql;
};

class CreatureQuery : public DB::Query
{
public:
	virtual void getSQL(std::string &sql) { sql = "select object_id, posture, rank from creature_objects where object_id between 770000201 and 770000205 order by object_id"; }
	virtual bool bindParameters() { return true; }
	virtual bool bindColumns() { return bindCol(object_id) && bindCol(posture) && bindCol(rank); }
	virtual QueryMode getExecutionMode() const { return MODE_SQL; }
	DB::BindableNetworkId object_id;
	DB::BindableInt32 posture, rank;
};

static bool run(DB::Session *s, char const *sql) { SqlQuery q(sql); bool ok = s->exec(&q); q.done(); return ok; }

// Exercise both backends with the same procedure, varray types, and the
// actual 15-column auction reader. No DatabaseProcess singleton is needed.
class AuctionInsert : public DB::Query
{
public:
	void getSQL(std::string &sql) override
	{
		sql = "begin cm_persister.insert_market_auctions(:id,:owner,:creator,:location,:bid,:price,"
		      ":timer,:oob,:description,:category,:name,:expires,:active,:size,:template,:count); end;";
	}
	bool bindParameters() override
	{
		return bindParameter(ids) && bindParameter(ids) && bindParameter(ids) && bindParameter(ids)
			&& bindParameter(ones) && bindParameter(ones) && bindParameter(ones)
			&& bindParameter(descriptions) && bindParameter(descriptions) && bindParameter(ones)
			&& bindParameter(names) && bindParameter(ones) && bindParameter(ones) && bindParameter(ones)
			&& bindParameter(templates) && bindParameter(count);
	}
	bool bindColumns() override { return true; }
	QueryMode getExecutionMode() const override { return MODE_PROCEXEC; }
	DB::BindableVarrayString ids, names, descriptions;
	DB::BindableVarrayNumber ones, templates;
	DB::BindableInt32 count;
};

static void auctionRoundTrip(DB::Session *session, std::string const &schema)
{
	check(run(session, "insert into auction_locations(location_id, owner_id, location_name, empty_date, "
		"last_access_date, inactive_date) values (770000290,0,'test bazaar',0,0,0)"), "seed auction terminal");
	Unicode::String const name = Unicode::String(3977, uint16('x')) + Unicode::narrowToWide("Ore\tname") + uint16(0) + Unicode::narrowToWide(" (iron)     42");
	Unicode::String const desc = Unicode::String(3986, uint16('d')) + Unicode::narrowToWide("line 1\t") + uint16(0) + Unicode::narrowToWide("line 2");
	check(name.size() == 4000 && desc.size() == 4000, "test both auction fields at the 4000-byte limit");
	AuctionInsert q;
	q.count.setValue(1);
	check(q.ids.create(session, "VAOFSTRING", schema, 1000) && q.ids.push_back(std::string("770000290"))
		&& q.ones.create(session, "VAOFNUMBER", schema) && q.ones.push_back(int32_t(1))
		&& q.templates.create(session, "VAOFNUMBER", schema) && q.templates.push_back(int32_t(-1))
		&& q.names.create(session, "VAOFLONGSTRING", schema, 4000) && q.names.push_back(name)
		&& q.descriptions.create(session, "VAOFLONGSTRING", schema, 4000) && q.descriptions.push_back(desc)
		&& session->exec(&q), "save auction name, resource quantity, description and template CRC");
	q.done();
	q.ids.free();
	q.ones.free();
	q.templates.free();
	q.names.free();
	q.descriptions.free();

	DBQuery::MarketAuctionsQuerySelect read("");
	bool found = false;
	bool const ok = session->exec(&read);
	int rows = 0;
	while (ok && (rows = read.fetch()) > 0)
		for (int i = 0; i < rows; ++i)
		{
			auto const &row = read.getData()[i];
			if (row.item_id.getValue().getValue() != 770000290)
				continue;
			found = row.item_name.getValue() == name && row.user_description.getValue() == desc
				&& row.object_template_id.getValue() == UINT32_MAX && row.item_size.getValue() == 1;
		}
	read.done();
	check(ok && rows == 0 && found, "auction reload preserves NULs, tabs, quantity, template CRC and size");
}

int main()
{
	DB::Server::setFatalOnError(false);
	Int32TestConnection::Parameters const parameters = Int32TestConnection::fromEnvironment();
	DB::Server *server = DB::Server::create(parameters.dsn.c_str(), parameters.user.c_str(), parameters.password.c_str(), DB::PROTOCOL_DEFAULT, false);
	DB::Session *session = server->getSession();
	check(session != nullptr, "connected to the scratch schema");
	if (!session)
		return 1;
	session->setAutoCommitMode(false);
	auctionRoundTrip(session, parameters.schemaOwner());
#ifdef DBLIBRARY_POSTGRESQL
	PerThreadData::install();
	ConfigFile::install();
	ConfigServerDatabase::install();
	{
		check(run(session, "insert into objects (object_id,contained_by,deleted,scene_id,node_x,node_z,player_controlled,load_contents) values "
			"(770000211,0,0,'test,one',-4,7,'N','Y'),(770000212,770000211,0,'test,one',-4,7,'N','N'),"
			"(770000213,0,0,'test,two',-4,7,'N','Y'),(770000214,0,0,'test,one',-5,7,'N','N'),"
			"(770000215,0,0,'test,one',-4,7,'Y','N'),(770000216,0,1,'test,one',-4,7,'N','N')"),
			"seed two scenes with contents, a neighboring chunk, a player and a deleted object");
		ChunkLocator first(-4, 7, "test,one", 1, true);
		ChunkLocator second(-4, 7, "test,two", 1, true);
		ChunkLocator empty(7, -4, "test,one", 1, true);
		ChunkLocator duplicate(-4, 7, "test,one", 1, true);
		std::vector<ChunkLocator *> chunks = {&empty, &first, &second, &duplicate};
		int total = 0;
		check(ChunkLocator::locateBatch(session, chunks, total) && total == 3, "chunk batch loads roots and descendants once");
		check(run(session, "do $$ begin if (select array_agg(object_id order by object_id) from pg_temp.object_list) "
			"is distinct from array[770000211,770000212,770000213]::bigint[] then raise exception 'wrong chunk contents'; end if; end $$"),
			"chunk batch keeps scene, coordinates and eligibility paired");
		check(ChunkLocator::locateBatch(session, chunks, total) && total == 0, "repeat chunk batch adds no duplicate objects");
		check(run(session, "delete from pg_temp.object_list"), "reset temporary snapshot list");
		// The default load group holds 200 chunks. A match at the end
		// catches truncated arrays or result sets at a fetch boundary.
		std::vector<ChunkLocator *> full(199, &empty);
		full.push_back(&first);
		check(ChunkLocator::locateBatch(session, full, total) && total == 2, "full batch includes its last chunk");
	}
#endif
	check(run(session, "insert into creature_objects (object_id, posture, rank) values (770000201, 0, 3)")
		&& run(session, "insert into creature_objects (object_id, posture, rank) values (770000202, 1, 256)")
		&& run(session, "insert into creature_objects (object_id, posture, rank) values (770000203, 128, 2)")
		&& run(session, "insert into creature_objects (object_id, posture, rank) values (770000204, null, null)")
		&& run(session, "insert into creature_objects (object_id, posture, rank) values (770000205, 0, 0)"),
		"seed creatures (0,3), (1,256), (128,2), (NULL,NULL), (0,0)");

	struct Loaded { NetworkId id; DB::BindableInt32 posture, rank; };
	std::vector<Loaded> rows;
	{
		CreatureQuery q;
		check(session->exec(&q), "select seeded creatures");
		while (q.fetch() > 0) { Loaded l; l.id = q.object_id.getValue(); l.posture = q.posture; l.rank = q.rank; rows.push_back(l); }
		q.done();
	}
	check(session->rollbackTransaction(), "rollback: the scratch schema is unchanged");
	check(rows.size() == 5, "five creature rows");
	if (rows.size() != 5) return 1;

	testQuestJournal(120);
	testQuestJournal(125);

	Tag const creatureTag = ServerCreatureObjectTemplate::ServerCreatureObjectTemplate_tag;

	// Even with both balances buffered, defer all offline debits to the
	// transaction. No reply may be sent by the buffer before it commits.
	{
		TestSnapshot s;
		NetworkId const &id = rows[0].id;
		s.newObject(id, 0x12345678u, creatureTag);
		auto *row = s.object(id);
		row->bank_balance = 5;
		row->cash_balance = 10;
		s.getMoneyFromOfflineObject(1, id, 16, id, "paid", "insufficient", {});
		s.getMoneyFromOfflineObject(1, id, 12, id, "paid", "insufficient", {});
		check(s.steps() == 1 && row->bank_balance.getValue() == 5 && row->cash_balance.getValue() == 10,
			"offline debits defer both success and insufficient funds to one transaction step");
		row->bank_balance.setNull();
		s.getMoneyFromOfflineObject(1, id, 8, id, "paid", "insufficient", {});
		check(s.steps() == 1 && row->bank_balance.isNull() && row->cash_balance.getValue() == 10,
			"a partial balance does not bypass the bank-first debit");
	}

	// good creature alone: prepares, and send() only fails for want of a connection
	{
		TestSnapshot s;
		s.newObject(rows[0].id, 0x12345678u, creatureTag);
		s.creature(rows[0].id)->posture = rows[0].posture;
		s.creature(rows[0].id)->rank = rows[0].rank;
		check(s.prepareSend(), "valid creature: prepareSend succeeds");
		check(s.preparedObjects() == 1 && s.preparedBaselines() > 0, "valid creature: baselines encoded");
	}
	// a snapshot with a good creature, then one whose rank (256) or posture (128)
	// does not fit: the whole snapshot is rejected and nothing encoded is kept
	for (size_t bad = 1; bad <= 2; ++bad)
	{
		TestSnapshot s;
		s.newObject(rows[0].id, 0x12345678u, creatureTag);
		s.creature(rows[0].id)->posture = rows[0].posture;
		s.creature(rows[0].id)->rank = rows[0].rank;
		s.newObject(rows[bad].id, 0x12345678u, creatureTag);
		s.creature(rows[bad].id)->posture = rows[bad].posture;
		s.creature(rows[bad].id)->rank = rows[bad].rank;
		bool const prepared = s.prepareSend();
		printf("  object %s: prepared=%d baselines=%zu objects=%zu\n", rows[bad].id.getValueString().c_str(), prepared ? 1 : 0, s.preparedBaselines(), s.preparedObjects());
		check(!prepared, bad == 1 ? "rank 256: prepareSend rejects the snapshot" : "posture 128: prepareSend rejects the snapshot");
		check(s.preparedBaselines() == 0 && s.preparedObjects() == 0, "rejected snapshot keeps no partial output (the valid creature's baselines are discarded too)");
		check(!s.prepareSend(), "rejection is sticky");
		check(!s.send(nullptr), "send() refuses a rejected snapshot before touching any connection");
	}

	// NULL rank and posture encode exactly as a creature with posture Upright
	// (0) and rank 0, the values a new CreatureObject gets
	{
		TestSnapshot nulls;
		nulls.newObject(rows[3].id, 0x12345678u, creatureTag);
		nulls.creature(rows[3].id)->posture = rows[3].posture;
		nulls.creature(rows[3].id)->rank = rows[3].rank;
		TestSnapshot zeros;
		zeros.newObject(rows[3].id, 0x12345678u, creatureTag);
		zeros.creature(rows[3].id)->posture = rows[4].posture;
		zeros.creature(rows[3].id)->rank = rows[4].rank;
		check(rows[3].rank.isNull() && rows[3].posture.isNull(), "the NULL creature reads NULL rank and posture");
		check(nulls.prepareSend() && zeros.prepareSend(), "NULL rank/posture: prepareSend succeeds (with a warning for each)");
		std::vector<unsigned char> const n = nulls.encodedBaselines();
		std::vector<unsigned char> const z = zeros.encodedBaselines();
		size_t firstDifference = 0;
		while (firstDifference < n.size() && firstDifference < z.size() && n[firstDifference] == z[firstDifference])
			++firstDifference;
		if (n != z)
			printf("  encoded sizes %zu and %zu, first difference at byte %zu\n", n.size(), z.size(), firstDifference);
		check(n == z && !n.empty(),
			"NULL rank/posture encode byte for byte as posture Upright (0), rank 0");

		// Sensitivity control: the same object with rank 1 must produce
		// different bytes. This catches an empty or unrelated measurement.
		TestSnapshot rankOne;
		rankOne.newObject(rows[3].id, 0x12345678u, creatureTag);
		rankOne.creature(rows[3].id)->posture = rows[4].posture;
		rankOne.creature(rows[3].id)->rank.setValue(int32_t(1));
		check(rankOne.prepareSend(), "rank 1 sensitivity control: prepareSend succeeds");
		check(rankOne.encodedBaselines() != z,
			"rank 1 sensitivity control: changing only rank changes the serialized message");
	}

	server->releaseSession(session);
	server->disconnect();
#ifdef DBLIBRARY_POSTGRESQL
	ExitChain::quit();
#endif
	printf("%s: %d failure(s)\n", s_failures == 0 ? "ALL PASSED" : "FAILED", s_failures);
	return s_failures == 0 ? 0 : 1;
}
