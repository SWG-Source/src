#ifndef INCLUDED_PostgresSession_H
#define INCLUDED_PostgresSession_H

#include "sharedDatabaseInterface/DbSession.h"
#include <libpq-fe.h>
#include <memory>

namespace DB
{
	using PgResult = std::unique_ptr<PGresult, decltype(&PQclear)>;

	class PostgresSession final : public Session
	{
	public:
		PostgresSession(std::string const &database, std::string const &user, std::string const &password);
		~PostgresSession() override;
		bool connect() override;
		bool disconnect() override;
		bool reset() override;
		bool setAutoCommitMode(bool autocommit) override;
		bool commitTransaction() override;
		bool rollbackTransaction() override;
		QueryImpl *createQueryImpl(Query *owner) const override;

		PgResult execute(std::string const &sql, int count, char const * const *values);
		bool error(char const *message);

	private:
		bool command(char const *sql);
		std::string const &m_database;
		std::string const &m_user;
		std::string const &m_password;
		PGconn *m_connection = nullptr;
		bool m_autocommit = true;
		bool m_rollbackOnly = false;
	};
}
#endif
