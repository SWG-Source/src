// ======================================================================
//
// ChunkLocator.cpp
// copyright (c) 2001 Sony Online Entertainment
//
// ======================================================================

#include "serverDatabase/FirstServerDatabase.h"
#include "serverDatabase/ChunkLocator.h"

#include <string>
#include <vector>

#include "serverDatabase/ConfigServerDatabase.h"
#include "serverDatabase/GameServerConnection.h"
#include "serverDatabase/GetChunkQuery.h"
#include "serverNetworkMessages/ChunkCompleteMessage.h"
#include "sharedDatabaseInterface/DbSession.h"
#include "sharedFoundation/Clock.h"
#include "sharedLog/Log.h"

#ifdef DBLIBRARY_POSTGRESQL
#include "sharedDatabaseInterface/DbBindableVarray.h"

namespace
{
	// Keep the server's existing load group. The database still runs the
	// same chunk loader in request order, with one round trip per group.
	class ChunkBatchQuery final : public DB::Query
	{
	public:
		DB::BindableVarrayString scenes;
		DB::BindableVarrayNumber x, z;
		DB::BindableInt32 count;

		void getSQL(std::string &sql) override
		{
			sql = "select loader_load_chunk_object_list(c.scene, c.x, c.z) "
			      "from unnest($1::varchar[], $2::integer[], $3::integer[]) "
			      "with ordinality c(scene, x, z, seq) order by c.seq";
		}
		bool bindParameters() override { return bindParameter(scenes) && bindParameter(x) && bindParameter(z); }
		bool bindColumns() override { return bindCol(count); }
	};
}

bool ChunkLocator::locateBatch(DB::Session *session, std::vector<ChunkLocator *> const &chunks, int &objectsLocated)
{
	ChunkBatchQuery query;
	if (!query.scenes.create(session, "", "", 50) || !query.x.create(session, "", "") || !query.z.create(session, "", ""))
		return false;
	for (ChunkLocator const *chunk : chunks)
	{
		if (!query.scenes.push_back(false, *chunk->m_sceneId) || !query.x.push_back(chunk->m_nodeX) || !query.z.push_back(chunk->m_nodeZ))
			return false;
	}

	bool ok = session->exec(&query);
	objectsLocated = 0;
	for (ChunkLocator *chunk : chunks)
	{
		if (!ok || query.fetch() != 1 || query.count.isNull())
		{
			ok = false;
			break;
		}
		chunk->m_objectCount = query.count.getValue();
		objectsLocated += chunk->m_objectCount;
	}
	ok = ok && query.fetch() == 0;
	query.done();
	return ok;
}
#endif

// ======================================================================

ChunkLocator::ChunkLocator(int nodeX, int nodeZ, const std::string &sceneId, uint32 serverId, bool wantChunkCompleteMessage) :
		ObjectLocator(),
		m_nodeX(nodeX),
		m_nodeZ(nodeZ),
		m_sceneId(new std::string(sceneId)),
		m_objectCount(0),
		m_queryTime(0),
		m_serverId(serverId),
		m_wantChunkCompleteMessage(wantChunkCompleteMessage)
{
}

// ----------------------------------------------------------------------

ChunkLocator::~ChunkLocator()
{
	if (ConfigServerDatabase::getLogChunkLoading())
		LOG("ChunkLocator",("Chunk %s (%i,%i) (server %u) -- %i objects %i ms",m_sceneId->c_str(), m_nodeX, m_nodeZ, m_serverId, m_objectCount,m_queryTime));

	delete m_sceneId;
	m_sceneId=0;
}

// ======================================================================

bool ChunkLocator::locateObjects(DB::Session *session, const std::string &schema, int &objectsLocated)
{
	NOT_NULL(session);
	
	DBQuery::GetChunkQuery qry(schema);
	qry.setChunk(*m_sceneId, m_nodeX, m_nodeZ);
	uint64_t const startTime = Clock::timeMs();

	bool rval = session->exec(&qry);
	qry.done();

	m_objectCount = qry.getObjectCount();
	m_queryTime = Clock::durationMs<int>(startTime, Clock::timeMs());

	objectsLocated = m_objectCount;
	return rval;
}

// ----------------------------------------------------------------------

void ChunkLocator::sendPostBaselinesCustomData(GameServerConnection &conn) const
{
	if (m_wantChunkCompleteMessage)
		conn.queueCompletedChunk(m_nodeX, m_nodeZ);
}

// ======================================================================
