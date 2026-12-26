#include "sharedDatabaseInterface/FirstSharedDatabaseInterface.h"
#include "PostgresServer.h"
#include "PostgresSession.h"
#include "sharedLog/Log.h"

#include <cstring>

namespace DB
{
PostgresServer::PostgresServer(char const *database, char const *user, char const *password, bool useMemoryManager) :
	Server(database, user, password, useMemoryManager),
	m_database(database),
	m_user(user),
	m_password(password)
{
}

PostgresServer::~PostgresServer()
{
	disconnect();
}

Session *PostgresServer::createSession()
{
	return new PostgresSession(m_database, m_user, m_password);
}

PostgresSession::PostgresSession(std::string const &database, std::string const &user, std::string const &password) :
	m_database(database),
	m_user(user),
	m_password(password)
{
}

PostgresSession::~PostgresSession()
{
	disconnect();
}

bool PostgresSession::connect()
{
	disconnect();
	// expand_dbname accepts a plain DB name, URI, or libpq conninfo. Keep
	// credentials separate so punctuation in them cannot change the DSN.
	char const *keys[] = { "connect_timeout", "dbname", "user", "password", "client_encoding", nullptr };
	char const *values[] = { "10", m_database.c_str(), m_user.c_str(), m_password == "@libpq" ? nullptr : m_password.c_str(), "UTF8", nullptr };
	m_connection = PQconnectdbParams(keys, values, 1);
	if (!m_connection || PQstatus(m_connection) != CONNECTION_OK)
	{
		LOG("DatabaseError", ("PostgreSQL connection failed: %s", m_connection ? PQerrorMessage(m_connection) : "allocation failed"));
		disconnect();
		return false;
	}
	// A manually launched server may bypass Ant. Never decode ordinary
	// private-use characters in an unconverted world as escaped bytes.
	PgResult format(PQexec(m_connection,
		"select version = 1 and ascii(encoded_nul) = 983040 and current_setting('server_encoding') = 'UTF8' "
		"from public.swg_text_format"), PQclear);
	if (!format || PQresultStatus(format.get()) != PGRES_TUPLES_OK || PQntuples(format.get()) != 1 ||
	    std::strcmp(PQgetvalue(format.get(), 0, 0), "t") != 0)
	{
		LOG("DatabaseError", ("Expected SWG PostgreSQL text format 1. Check the database and run ant update_swg with the world stopped. %s",
		                      PQerrorMessage(m_connection)));
		disconnect();
		return false;
	}
	connected = true;
	return true;
}

bool PostgresSession::disconnect()
{
	if (m_connection)
		PQfinish(m_connection);
	m_connection = nullptr;
	connected = false;
	m_autocommit = true;
	m_rollbackOnly = false;
	return true;
}

bool PostgresSession::error(char const *message)
{
	// Server errors abort a PostgreSQL transaction. Client-side failures
	// (binds, result widths, conversion errors) must have the same effect.
	if (!m_autocommit)
		m_rollbackOnly = true;
	LOG("DatabaseError", ("PostgreSQL: %s", message));
	FATAL(getFatalOnError() || Server::getFatalOnError(), ("PostgreSQL: %s", message));
	return false;
}

bool PostgresSession::command(char const *sql)
{
	PgResult result(PQexec(m_connection, sql), PQclear);
	if (!result || PQresultStatus(result.get()) != PGRES_COMMAND_OK)
		return error(PQerrorMessage(m_connection));
	// PostgreSQL can report PGRES_COMMAND_OK with a ROLLBACK command tag
	// when asked to commit a failed transaction.
	if (std::strcmp(PQcmdStatus(result.get()), sql) != 0)
		return error("unexpected transaction status");
	return true;
}

bool PostgresSession::reset()
{
	// Workers keep their session across requests. Never let an uncommitted
	// snapshot, failed transaction, or its temporary rows leak to the next one.
	m_autocommit = true;
	if (connected && PQstatus(m_connection) == CONNECTION_OK && rollbackTransaction())
		return true;
	return connect();
}

bool PostgresSession::setAutoCommitMode(bool autocommit)
{
	if (autocommit && !m_autocommit && !commitTransaction())
		return false;
	m_autocommit = autocommit;
	return true;
}

bool PostgresSession::commitTransaction()
{
	if (m_rollbackOnly)
	{
		rollbackTransaction();
		return false;
	}
	return connected && (PQtransactionStatus(m_connection) == PQTRANS_IDLE || command("COMMIT"));
}

bool PostgresSession::rollbackTransaction()
{
	if (!connected || (PQtransactionStatus(m_connection) != PQTRANS_IDLE && !command("ROLLBACK")))
		return false;
	m_rollbackOnly = false;
	return true;
}

PgResult PostgresSession::execute(std::string const &sql, int count, char const * const *values)
{
	setLastQueryStatement(sql);
	// A manual-commit client can commit several successive batches without
	// calling setAutoCommitMode again. Start each transaction on first use.
	if (!connected || m_rollbackOnly || (!m_autocommit && PQtransactionStatus(m_connection) == PQTRANS_IDLE && !command("BEGIN")))
		return PgResult(nullptr, PQclear);

	PgResult result(PQexecParams(m_connection, sql.c_str(), count, nullptr, values, nullptr, nullptr, 0), PQclear);
	if (!result || (PQresultStatus(result.get()) != PGRES_TUPLES_OK && PQresultStatus(result.get()) != PGRES_COMMAND_OK))
	{
		LOG("DatabaseError", ("PostgreSQL statement: %s", sql.c_str()));
		error(PQerrorMessage(m_connection));
		result.reset();
	}
	return result;
}
}
