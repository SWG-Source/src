// ======================================================================
//
// TaskObjectTemplateListUpdater.cpp
// copyright (c) 2003 Sony Online Entertainment
//
// ======================================================================

#include "SwgDatabaseServer/FirstSwgDatabaseServer.h"
#include "TaskObjectTemplateListUpdater.h"

#include <fstream>
#include <sstream>
#include "sharedDatabaseInterface/DbSession.h"
#include "sharedLog/Log.h"

// ======================================================================
// Update the object_templates table based on the contents of the crc string table file
// This file can be found in:
//     ../../dsrc/sku.0/sys.server/built/game/misc/object_template_crc_string_table.tab
//
namespace
{
	class TemplateQuery : public DB::Query
	{
	public:
		explicit TemplateQuery(bool insert) : m_insert(insert) {}
		void getSQL(std::string &sql) override
		{
			if (!m_insert)
				sql = "delete from object_templates";
			else
				sql = getProtocol() == DB::PROTOCOL_POSTGRESQL
				    ? "insert into object_templates(id, name) values ($1, $2)"
				    : "insert into object_templates(id, name) values (:id, :name)";
		}
		bool bindParameters() override { return !m_insert || (bindParameter(id) && bindParameter(name)); }
		bool bindColumns() override { return true; }
		QueryMode getExecutionMode() const override { return MODE_DML; }
		DB::BindableUint32 id;
		DB::BindableString<255> name;
	private:
		bool const m_insert;
	};
}

bool TaskObjectTemplateListUpdater::process(DB::Session *session)
{
	if (m_sPath.empty())
		return true;
	std::ifstream in(m_sPath.c_str());
	if (!in)
	{
		LOG("TaskObjectTemplateListUpdater", ("Could not open %s", m_sPath.c_str()));
		return true;
	}

	// Replace the list atomically. The queue rolls back failed tasks.
	if (!session->setAutoCommitMode(false))
		return false;
	TemplateQuery clear(false);
	if (!session->exec(&clear))
		return false;
	clear.done();

	TemplateQuery insert(true);
	std::string line;
	size_t count = 0;
	while (std::getline(in, line))
	{
		std::istringstream fields(line);
		uint32_t id;
		std::string name;
		if (!(fields >> std::hex >> id >> name) || name.size() > 255)
		{
			LOG("TaskObjectTemplateListUpdater", ("Invalid template at line %lu", static_cast<unsigned long>(count + 1)));
			return false;
		}
		insert.id = id;
		insert.name = name;
		if (!session->exec(&insert))
			return false;
		++count;
	}
	insert.done();
	return count && in.eof() && !in.bad() && session->commitTransaction();
}

// ----------------------------------------------------------------------

void TaskObjectTemplateListUpdater::onComplete()
{
}
