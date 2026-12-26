#ifndef INCLUDED_PostgresServer_H
#define INCLUDED_PostgresServer_H

#include "sharedDatabaseInterface/DbServer.h"

namespace DB
{
	class PostgresServer final : public Server
	{
	public:
		PostgresServer(char const *dsn, char const *uid, char const *pwd, bool useMemoryManager);
		~PostgresServer() override;
		Session *createSession() override;

	private:
		// Server's legacy fixed-length DSN is too short for libpq connection strings.
		std::string const m_database;
		std::string const m_user;
		std::string const m_password;
	};
}
#endif
