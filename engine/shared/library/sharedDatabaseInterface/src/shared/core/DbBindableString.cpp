// ======================================================================
//
// DBBindableString.cpp
// copyright (c) 2001 Sony Online Entertainment
//
// ======================================================================

#include "sharedDatabaseInterface/FirstSharedDatabaseInterface.h"
#include "sharedDatabaseInterface/DbBindableString.h"

// ======================================================================

std::string DB::BindableStringBase::outputValue() const
{
	if (isNull())
		return "NULL";
	return '"' + std::string(m_buffer, static_cast<size_t>(indicator)) + '"';
}

// ======================================================================
