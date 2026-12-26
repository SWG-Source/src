// ======================================================================
//
// ChunkLocator.h
// copyright (c) 2001 Sony Online Entertainment
//
// ======================================================================

#ifndef INCLUDED_ChunkLocator_H
#define INCLUDED_ChunkLocator_H

#include "serverDatabase/ObjectLocator.h"

#ifdef DBLIBRARY_POSTGRESQL
#include <vector>
#endif

// ======================================================================

/**
 * Given a sceneID and map coordinates, locates all the objects in that
 * chunk.  Adds them to the list of objects to be loaded by the Snapshot.
 */
class ChunkLocator : public ObjectLocator
{
  public:
	ChunkLocator(int nodeX, int nodeZ, const std::string &sceneId, uint32 serverId, bool wantChunkCompleteMessage);
	virtual ~ChunkLocator();
	
  public:
	virtual bool locateObjects(DB::Session *session, const std::string &schema, int &objectsLocated);
	virtual void sendPostBaselinesCustomData(GameServerConnection &conn) const;

#ifdef DBLIBRARY_POSTGRESQL
	static bool locateBatch(DB::Session *session, std::vector<ChunkLocator *> const &chunks, int &objectsLocated);
#endif

  private:
	int m_nodeX;
	int m_nodeZ;
	std::string *m_sceneId;
	int m_objectCount;
	int m_queryTime;
	uint32 m_serverId;
	bool m_wantChunkCompleteMessage;

  private:
	ChunkLocator &operator=(const ChunkLocator&); //disable
	ChunkLocator(const ChunkLocator&); //disable
};

// ======================================================================

#endif
