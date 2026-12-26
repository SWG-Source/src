// ======================================================================
//
// TaskObjectTemplateListUpdater.h
// copyright (c) 2004 Sony Online Entertainment
//
// ======================================================================

#ifndef INCLUDED_TaskObjectTemplateListUpdater_H
#define INCLUDED_TaskObjectTemplateListUpdater_H

// ======================================================================

#include "sharedDatabaseInterface/DbQuery.h"
#include "sharedDatabaseInterface/DbTaskRequest.h"
#include "sharedDatabaseInterface/Bindable.h"
#include <time.h>

// ======================================================================

/**
 * Refreshes the object template CRC table from a generated tab file.
 */
class TaskObjectTemplateListUpdater : public DB::TaskRequest
{
  public:
			    TaskObjectTemplateListUpdater( const char* sPath ) { m_sPath = sPath; }

	virtual bool        process             (DB::Session *session);
	virtual void        onComplete          ();

  private:
	std::string         m_sPath;
};

#endif
