// ClientConnection.cpp
// copyright 2000 Verant Interactive
// Author: Justin Randall


//-----------------------------------------------------------------------

#include "FirstLoginServer.h"
#include "ClientConnection.h"
#include "../../../ConnectionServer/src/shared/AccountTimeApi.h"

#if defined(SWG_DATAGRAM_DRIVER)
#include "sharedNetwork/UdpConnectionMT.h"
#endif
#include "DatabaseConnection.h"
#include "ConfigLoginServer.h"
#include "serverUtility/AdminAccountManager.h"
#include "SessionApiClient.h"
#include "sharedLog/Log.h"
#include "sharedNetworkMessages/ClientLoginMessages.h"
#include "sharedNetworkMessages/DeleteCharacterMessage.h"
#include "sharedNetworkMessages/DeleteCharacterReplyMessage.h"
#include "sharedNetworkMessages/ErrorMessage.h"
#include "sharedNetworkMessages/GenericValueTypeMessage.h"
#include "sharedNetworkMessages/LoginEnumCluster.h"

#include "sharedFoundation/CrcConstexpr.hpp"
#include "sharedFoundation/StationIdFromAccountName.h"

#include "Session/CommonAPI/CommonAPI.h"
#include "webAPI.h"
#include "jsonWebAPI.h"

//-----------------------------------------------------------------------

ClientConnection::ClientConnection(UdpConnectionMT *u, TcpClient *t)
        : ServerConnection(u, t), m_clientId(0), m_isValidated(false), m_isSecure(false), m_adminLevel(-1),
          m_stationId(0), m_requestedAdminSuid(0), m_gameBits(0), m_subscriptionBits(0),
          m_waitingForCharacterLoginDeletion(false), m_waitingForCharacterClusterDeletion(false) {
}

//-----------------------------------------------------------------------

ClientConnection::~ClientConnection() {
    AccountTimeApi::cancel(this);
}

//-----------------------------------------------------------------------

void ClientConnection::onConnectionClosed() {
    AccountTimeApi::cancel(this);
    // client has disconnected
    if (m_stationId) {
        DEBUG_REPORT_LOG(true, ("Client %u disconnected\n", m_stationId));
        LOG("LoginClientConnection", ("onConnectionClosed() for stationId (%u) at IP (%s)", m_stationId, getRemoteAddress().c_str()));
    }

    LoginServer::getInstance().removeClient(m_clientId);

    /* if ((ConfigLoginServer::getValidateStationKey() || ConfigLoginServer::getDoSessionLogin()) && !m_isValidated) {
         SessionApiClient *session = LoginServer::getInstance().getSessionApiClient();
         if (session) {
             session->dropClient(this);
         }
     }*/

}

//-----------------------------------------------------------------------

void ClientConnection::onConnectionOpened() {
    m_clientId = LoginServer::getInstance().addClient(*this);
    setOverflowLimit(ConfigLoginServer::getClientOverflowLimit());

    LOG("LoginClientConnection", ("onConnectionOpened() for stationId (%u) at IP (%s)", m_stationId, getRemoteAddress().c_str()));
}

//-----------------------------------------------------------------------

void ClientConnection::onReceive(const Archive::ByteStream &message) {
    try {
        //Handle all client messages here.  Do not forward out.
        Archive::ReadIterator ri = message.begin();
        GameNetworkMessage m(ri);
        ri = message.begin();

        const uint32 messageType = m.getType();

        //Validation check
        if (!getIsValidated() && messageType != constcrc("LoginClientId")) {
            //Receiving message from unvalidated client.  Pitch it.
            DEBUG_WARNING(true, ("Received %s message from unknown, unvalidated client", m.getCmdName().c_str()));
            return;
        }

        switch (messageType) {
            case constcrc("LoginClientId") : {
                // send the client the server "now" Epoch time so that the
                // client has an idea of how much difference there is between
                // the client's Epoch time and the server Epoch time
                GenericValueTypeMessage <int32> const serverNowEpochTime("ServerNowEpochTime", static_cast<int32>(::time(nullptr)));
                send(serverNowEpochTime, true);

                LoginClientId id(ri);

                // verify version
#if PRODUCTION == 1
                if(!ConfigLoginServer::getValidateClientVersion() || id.getVersion() == GameNetworkMessage::NetworkVersionId)
                {
                    validateClient(id.getId(), id.getKey());
                }
                else
                {
                    LOG("CustomerService", ("Login:LoginServer dropping client (stationId=[%u], ip=[%s], id=[%s], version=[%s]) because of network version mismatch (required version=[%s])", m_stationId, getRemoteAddress().c_str(), id.getId().c_str(), id.getVersion().c_str(), GameNetworkMessage::NetworkVersionId.c_str()));
                    // disconnect is handled on the client side, as soon as it recieves this message
#if _DEBUG
                    LoginIncorrectClientId incorrectId(GameNetworkMessage::NetworkVersionId, ApplicationVersion::getInternalVersion());
#else
                    LoginIncorrectClientId incorrectId("", "");
#endif // _DEBUG
                    send(incorrectId, true);
                }
#else
                validateClient(id.getId(), id.getKey());
#endif // PRODUCTION == 1

                break;
            }
            case constcrc("RequestExtendedClusterInfo") : {
                LoginServer::getInstance().sendExtendedClusterInfo(*this);
                break;
            }
            case constcrc("DeleteCharacterMessage") : {
                DeleteCharacterMessage msg(ri);
                std::vector<NetworkId>::const_iterator f = std::find(m_charactersPendingDeletion.begin(), m_charactersPendingDeletion.end(), msg.getCharacterId());
                if ((m_waitingForCharacterLoginDeletion || m_waitingForCharacterClusterDeletion) &&
                    f != m_charactersPendingDeletion.end()) {
                    DeleteCharacterReplyMessage reply(DeleteCharacterReplyMessage::rc_ALREADY_IN_PROGRESS);
                    send(reply, true);
                } else {
                    if (LoginServer::getInstance().deleteCharacter(msg.getClusterId(), msg.getCharacterId(), getStationId())) {
                        m_waitingForCharacterLoginDeletion = true;
                        m_waitingForCharacterClusterDeletion = true;
                        m_charactersPendingDeletion.push_back(msg.getCharacterId());
                    } else {
                        DeleteCharacterReplyMessage reply(DeleteCharacterReplyMessage::rc_CLUSTER_DOWN);
                        send(reply, true);
                    }
                }
                break;
            }
        }
    } catch (const Archive::ReadException &readException) {
        WARNING(true, ("Archive read error (%s) on message from client. Disconnecting client.", readException.what()));
        disconnect();
    }
}

//-----------------------------------------------------------------------
// originally was used to validate station API credentials, now uses our custom api
void ClientConnection::validateClient(const std::string & id, const std::string & key)
{
    if (getIsValidated() || AccountTimeApi::pending(this)) return;
#if defined(SWG_DATAGRAM_DRIVER)
    // The version check remains in onReceive. No player-supplied login, password
    // or name-derived Station ID participates in a transport-authenticated login.
    if (LoginServer::requiresTransportLogin())
    {
        SwgDatagramDriver::Login login{};
        auto *peer = getUdpConnection();
        if (!peer || peer->TakeLogin(login, !id.empty() || !key.empty()) != SwgDatagramDriver::Verified ||
            !login.stationId || login.name[sizeof(login.name) - 1] != 0)
        {
            disconnect();
            return;
        }
        std::string const account(login.name);
        if (account.size() > MAX_ACCOUNT_NAME_LENGTH ||
            !AccountTimeApi::validLogin(account) ||
            !DatabaseConnection::getInstance().hasStationIdScheme() ||
            AdminAccountManager::getAdminLevel(account) > 0 ||
            LoginServer::getInstance().getValidatedClient(login.stationId))
        {
            disconnect();
            return;
        }
        StationId const station = login.stationId;
        auto complete = [this, station, account](bool ok, AccountTimeApi::Days)
        {
            if (!ok || getIsValidated() || LoginServer::getInstance().getValidatedClient(station))
            {
                disconnect();
                return;
            }
            LoginServer::getInstance().onValidateClient(station, account, this, true, nullptr, 0xFFFFFFFF, 0xFFFFFFFF);
        };
        if (!AccountTimeApi::checkTransport(this, station, account, complete)) disconnect();
        return;
    }
#endif
    // to avoid having to re-type this stupid var all over the place
    // ideally we wouldn't copy this here, but it would be a huge pain
    const std::string trimmedId = trim(id);
    const std::string trimmedKey = trim(key);

    // and to avoid funny business with atoi and casing
    // make it a separate var than the one we send the auth server
    const std::string lcaseId = StationIdFromAccountName::normalizeAccountName(id);

    // make sure username isn't too long
    if (lcaseId.length() > MAX_ACCOUNT_NAME_LENGTH) {
        ErrorMessage err("Login Failed", "Account name is too long!");
        this->send(err, true);
        return;
    }

    // the station id is derived with the scheme recorded in the login database
    DatabaseConnection const & database = DatabaseConnection::getInstance();
    if (!database.hasStationIdScheme()) {
        ErrorMessage err("Login Failed", "The login server is starting. Please try again shortly.");
        this->send(err, true);
        return;
    }
    StationId suid = StationIdFromAccountName::derive(lcaseId, database.getStationIdScheme());

    LOG("LoginClientConnection", ("validateClient() for stationId (%u) at IP (%s), id (%s)", suid, getRemoteAddress().c_str(), lcaseId.c_str()));

    int authOK = 0;
    std::string authURL(ConfigLoginServer::getExternalAuthUrl());
    if (!authURL.empty())
    {
        if(ConfigLoginServer::getUseJsonWebApi())
        {
            StellaBellum::webAPI api(authURL);

            api.addJsonData<std::string>("user_name", trimmedId);
            api.addJsonData<std::string>("user_password", trimmedKey);
            // Sent as the signed 32-bit value 32-bit builds always sent here
            // (their long is 32 bits), so auth services see the same id.
            api.addJsonData<int>("stationID", static_cast<int32>(suid));
            api.addJsonData<std::string>("ip", getRemoteAddress());
            api.addJsonData<std::string>("secretKey", ConfigLoginServer::getExternalAuthSecretKey());

            if (api.submit())
            {
                std::string msg(api.getString("message"));

                if(msg == "success") {
                    authOK = 1;
                }
                else
                {
                    ErrorMessage err("Login Message", msg);
                    this->send(err, true);
                }
            }
            else
            {
                ErrorMessage err("Login Failed", "request failed");
                this->send(err, true);
            }
        }
        else
        {
            std::ostringstream postBuf;
            postBuf << "user_name=" << trimmedId << "&user_password=" << trimmedKey << "&stationID=" << suid << "&ip=" << getRemoteAddress() << "&secretKey=" << ConfigLoginServer::getExternalAuthSecretKey();
            std::string response = webAPI::simplePost(authURL, std::string(postBuf.str()), "");

            if (response == "success") {
                authOK = 1;
            }
            else
            {
                ErrorMessage err("Login Failed", response);
                this->send(err, true);
            }
        }
    }
    else
    {
        authOK = 1;
    }

    if (!authOK) return;
    auto complete = [this, suid, lcaseId](bool ok, AccountTimeApi::Days)
    {
        if (!ok)
        {
            ErrorMessage error("Login Failed", "Account could not be resolved. Contact the server operator.");
            send(error, true);
            return;
        }
        LoginServer::getInstance().onValidateClient(suid, lcaseId, this, true, nullptr, 0xFFFFFFFF, 0xFFFFFFFF);
    };

    // Explicit opt-in only. Keep external authentication and legacy-only installations independent.
    if (!AccountTimeApi::shouldResolve(!authURL.empty()))
        complete(true, {});
    else if (AdminAccountManager::getAdminLevel(lcaseId) > 0 ||
             !AccountTimeApi::resolve(this, suid, lcaseId, complete,
                 trimmedKey.compare(0, 3, "SWG") == 0 ? trimmedKey : std::string()))
        complete(false, {});
}


// ----------------------------------------------------------------------------

/**
 * The character has been deleted from the login database.  1/2 of what is
 * required for character deletion.  If the character has already been deleted
 * from the cluster, send the reply message to the client.
 */
void ClientConnection::onCharacterDeletedFromLoginDatabase(const NetworkId &characterId) {
    m_waitingForCharacterLoginDeletion = false;
    if (!m_waitingForCharacterClusterDeletion) {
        std::vector<NetworkId>::iterator f = std::find(m_charactersPendingDeletion.begin(), m_charactersPendingDeletion.end(), characterId);
        if (f != m_charactersPendingDeletion.end()) {
            m_charactersPendingDeletion.erase(f);
        }

        DeleteCharacterReplyMessage reply(DeleteCharacterReplyMessage::rc_OK);
        send(reply, true);
        LOG("CustomerService", ("Player:deleted character %s for stationId %u at IP: %s", characterId.getValueString().c_str(), m_stationId, getRemoteAddress().c_str()));
    }
}

// ----------------------------------------------------------------------

void ClientConnection::onCharacterDeletedFromCluster(const NetworkId &characterId) {
    m_waitingForCharacterClusterDeletion = false;
    if (!m_waitingForCharacterLoginDeletion) {
        std::vector<NetworkId>::iterator f = std::find(m_charactersPendingDeletion.begin(), m_charactersPendingDeletion.end(), characterId);
        if (f != m_charactersPendingDeletion.end()) {
            m_charactersPendingDeletion.erase(f);

            // TODO: send api request and decrement # characters on this account/subaccount
        }

        DeleteCharacterReplyMessage reply(DeleteCharacterReplyMessage::rc_OK);
        send(reply, true);
        LOG("CustomerService", ("Player:deleted character %s for stationId %u at IP: %s", characterId.getValueString().c_str(), m_stationId, getRemoteAddress().c_str()));
    }
}

// ----------------------------------------------------------------------

StationId ClientConnection::getRequestedAdminSuid() const {
    return m_requestedAdminSuid;
}

// ======================================================================
