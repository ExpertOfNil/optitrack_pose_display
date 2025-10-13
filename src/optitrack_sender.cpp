#include <NatNetCAPI.h>
#include <NatNetClient.h>
#include <NatNetTypes.h>
#include <arpa/inet.h>
#include <stdio.h>
#include <unistd.h>

#include <cinttypes>
#include <csignal>
#include <cstdlib>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "common.h"
#include "network.c"

#define CLIENT_NAME "NatNet Client"

#ifndef MAX_CONNECT_ATTEMPTS
#define MAX_CONNECT_ATTEMPTS 0
#endif

#ifndef DEFAULT_RIGIDBODY_ID
#define DEFAULT_RIGIDBODY_ID 53
#endif

#ifdef _WIN32
#define SNPRINTF _snprintf_s
#else
#define SNPRINTF snprintf
#endif

// NatNet Callbacks
void NATNET_CALLCONV ServerDiscoveredCallback(
    const sNatNetDiscoveredServer* pDiscoveredServer, void* pUserContext
);
void NATNET_CALLCONV DataHandler(
    sFrameOfMocapData* data, void* pUserData
);  // receives data from the server
void NATNET_CALLCONV MessageHandler(
    Verbosity msgType, const char* msg
);  // receives NatNet error messages

// Write output to file
void WriteHeader(FILE* fp, sDataDescriptions* pDataDefs);
void WriteFrame(FILE* fp, sFrameOfMocapData* data);
void WriteFooter(FILE* fp);

// Helper functions
int ConnectClient();
bool UpdateDataDescriptions(bool printToConsole);
void UpdateDataToDescriptionMaps(sDataDescriptions* pDataDefs);
void PrintDataDescriptions(sDataDescriptions* pDataDefs);
int ProcessKeyboardInput();
void OutputFrameQueueToConsole();
int send_pose(int32_t rigidbody_id, int send_fd, struct sockaddr_in* send_addr);

// static const ConnectionType kDefaultConnectionType =
// ConnectionType_Multicast;
static const ConnectionType kDefaultConnectionType = ConnectionType_Unicast;
static const int kMaxMessageLength = 256;

// Connection variables
NatNetClient* g_pClient = NULL;
sNatNetClientConnectParams g_connectParams;
sServerDescription g_serverDescription;

// Server Discovery (optional)
std::vector<sNatNetDiscoveredServer> g_discoveredServers;
char g_discoveredMulticastGroupAddr[kNatNetIpv4AddrStrLenMax] =
    NATNET_DEFAULT_MULTICAST_ADDRESS;

// DataDescriptions to Frame Data Lookup maps
sDataDescriptions* g_pDataDefs = NULL;
std::map<int, int> g_AssetIDtoAssetDescriptionOrder;
std::map<int, std::string> g_AssetIDtoAssetName;
bool gUpdatedDataDescriptions = false;
bool gNeedUpdatedDataDescriptions = true;

std::string strDefaultLocal = "";
std::string strDefaultMotive = "";

// Frame Queue
typedef struct MocapFrameWrapper {
    std::shared_ptr<sFrameOfMocapData> data;
    double transitLatencyMillisec;
    double clientLatencyMillisec;
} MocapFrameWrapper;
std::timed_mutex gNetworkQueueMutex;
std::deque<MocapFrameWrapper> gNetworkQueue;
const int kMaxQueueSize = 500;

// Misc
FILE* g_outputFile = NULL;
int g_analogSamplesPerMocapFrame = 0;
float gSmoothingValue = 0.1f;
bool gPauseOutput = false;

void printfBits(uint64_t val, int nBits) {
    for (int i = nBits - 1; i >= 0; i--) {
        printf("%d", (int)(val >> i) & 0x01);
    }
    printf("\n");
}

/**
 * \brief Simple NatNet client
 *
 * \param argc Number of input arguments.
 * \param argv Array of input arguments.
 * \return NatNetTypes.h error code.
 */
int main(int argc, char* argv[]) {
    // Print NatNet client version info
    unsigned char ver[4];
    NatNet_GetVersion(ver);
    printf(
        "NatNet Client Version: %d.%d.%d.%d\n", ver[0], ver[1], ver[2], ver[3]
    );

    // Install logging callback
    NatNet_SetLogCallback(MessageHandler);

    // Create NatNet client
    g_pClient = new NatNetClient();

    // Set the frame callback handler
    g_pClient->SetFrameReceivedCallback(
        DataHandler, g_pClient
    );  // this function will receive data from the server

    // [Optional] Automatic Motive server discovery
    // If no arguments were specified on the command line, attempt to discover
    // servers on the local network.
    if ((argc == 1) && (strDefaultLocal.empty() && strDefaultMotive.empty())) {
        // An example of synchronous server discovery.
#if 0
        const unsigned int kDiscoveryWaitTimeMillisec = 5 * 1000; // Wait 5 seconds for responses.
        const int kMaxDescriptions = 10; // Get info for, at most, the first 10 servers to respond.
        sNatNetDiscoveredServer servers[kMaxDescriptions];
        int actualNumDescriptions = kMaxDescriptions;
        NatNet_BroadcastServerDiscovery( servers, &actualNumDescriptions );

        if ( actualNumDescriptions < kMaxDescriptions )
        {
            // If this happens, more servers responded than the array was able to store.
        }
#endif
        // Do asynchronous server discovery.
        printf("Looking for servers on the local network.\n");

        NatNetDiscoveryHandle discovery;
        NatNet_CreateAsyncServerDiscovery(&discovery, ServerDiscoveredCallback);
        if (g_discoveredServers.size() == 0) {
            LOG_ERROR(
                "Found %ld optitrack servers.", g_discoveredServers.size()
            );
            return EXIT_FAILURE;
        } else {
            LOG_INFO(
                "Found %ld optitrack servers.", g_discoveredServers.size()
            );
        }

        // Use the first available server
        const sNatNetDiscoveredServer& discoveredServer =
            g_discoveredServers[0];

        if (discoveredServer.serverDescription.bConnectionInfoValid) {
            // Build the connection parameters.
            SNPRINTF(
                g_discoveredMulticastGroupAddr,
                sizeof g_discoveredMulticastGroupAddr,
                "%" PRIu8 ".%" PRIu8 ".%" PRIu8 ".%" PRIu8 "",
                discoveredServer.serverDescription
                    .ConnectionMulticastAddress[0],
                discoveredServer.serverDescription
                    .ConnectionMulticastAddress[1],
                discoveredServer.serverDescription
                    .ConnectionMulticastAddress[2],
                discoveredServer.serverDescription.ConnectionMulticastAddress[3]
            );

            g_connectParams.connectionType =
                discoveredServer.serverDescription.ConnectionMulticast
                    ? ConnectionType_Multicast
                    : ConnectionType_Unicast;
            g_connectParams.serverCommandPort =
                discoveredServer.serverCommandPort;
            g_connectParams.serverDataPort =
                discoveredServer.serverDescription.ConnectionDataPort;
            g_connectParams.serverAddress = discoveredServer.serverAddress;
            g_connectParams.localAddress = discoveredServer.localAddress;
            g_connectParams.multicastAddress = g_discoveredMulticastGroupAddr;
        } else {
            // We're missing some info because it's a legacy server.
            // Guess the defaults and make a best effort attempt to
            // connect.
            g_connectParams.connectionType = kDefaultConnectionType;
            g_connectParams.serverCommandPort =
                discoveredServer.serverCommandPort;
            g_connectParams.serverDataPort = 0;
            g_connectParams.serverAddress = discoveredServer.serverAddress;
            g_connectParams.localAddress = discoveredServer.localAddress;
            g_connectParams.multicastAddress = NULL;
        }

        NatNet_FreeAsyncServerDiscovery(discovery);
    } else {
        // Manually specify Motive server IP/connection type
        g_connectParams.localAddress = strDefaultLocal.c_str();
        g_connectParams.serverAddress = strDefaultMotive.c_str();
        g_connectParams.connectionType = kDefaultConnectionType;
        g_connectParams.serverCommandPort = 1510;
        g_connectParams.serverDataPort = 1511;
        g_connectParams.multicastAddress = g_discoveredMulticastGroupAddr;
        if (argc >= 2) {
            g_connectParams.serverAddress = argv[1];
        }
        if (argc >= 3) {
            g_connectParams.localAddress = argv[2];
        }
    }

    // Connect to Motive
    int iResult = ConnectClient();
    if (iResult != ErrorCode_OK) {
        printf("Error initializing client. See log for details. Exiting.\n");
        return 1;
    } else {
        printf("Client initialized and ready.\n");
    }

    // Get latest asset list from Motive
    gUpdatedDataDescriptions = UpdateDataDescriptions(true);
    if (!gUpdatedDataDescriptions) {
        printf(
            "[%s] ERROR : Unable to retrieve Data Descriptions from "
            "Motive.\n",
            CLIENT_NAME
        );
    } else {
        // Create data file for writing received stream into
        const char* szFile = "Client-output.pts";
        if (argc > 3) {
            szFile = argv[3];
        }
        g_outputFile = fopen(szFile, "w");
        if (!g_outputFile) {
            printf(
                "[%s] Error opening output file %s.  Exiting.\n",
                szFile,
                CLIENT_NAME
            );
        } else {
            WriteHeader(g_outputFile, g_pDataDefs);
        }
    }

    // Setup LoT connection
    struct sockaddr_in send_addr = {};
    send_addr.sin_family = AF_INET;
    // TODO (mmckenna): consider using inet_pton here
    send_addr.sin_addr.s_addr = inet_addr(DEFAULT_POSE_ADDR);
    send_addr.sin_port = htons(DEFAULT_POSE_PORT);
    // TODO (mmckenna): consider using inet_ntop here
    printf(
        "Packet destination: %s:%d\n",
        inet_ntoa(send_addr.sin_addr),
        DEFAULT_POSE_PORT
    );

    char ip_addr_str[INET_ADDRSTRLEN] = {};
    int32_t send_fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (send_fd < 0) {
        fprintf(
            stderr,
            "Failed to create socket at %s:%d\n",
            inet_ntoa(send_addr.sin_addr),
            DEFAULT_POSE_PORT
        );
    }

    float time = 0.0f;
    float time_inc = 0.05f;
    float amplitude = 20.0f;
    int32_t reverse = 1.0f;
    Pose pose = {
        .position = Vec3{0.0f, 0.0f, 0.0f},
        .rotation = Quat{0.0f, 0.0f, 0.0f, 1.0f},
    };

    // Main thread loop
    // Data will be delivered in a separate thread to DataHandler() callback
    // functon
    printf(
        "\n[%s] Client is connected to server and listening for "
        "data...\n",
        CLIENT_NAME
    );
    bool bRunning = true;
    while (bRunning) {
        // If Motive Asset list has changed, update our lookup maps
        if (gNeedUpdatedDataDescriptions) {
            gUpdatedDataDescriptions = UpdateDataDescriptions(false);
            if (gUpdatedDataDescriptions) {
                gNeedUpdatedDataDescriptions = false;
            }
        }

        // OutputFrameQueueToConsole();
        if (send_pose(DEFAULT_RIGIDBODY_ID, send_fd, &send_addr) !=
            EXIT_SUCCESS) {
            bRunning = false;
        }

        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }

    // Exiting - clean up
    if (g_pClient) {
        g_pClient->Disconnect();
        delete g_pClient;
        g_pClient = NULL;
    }
    if (g_outputFile) {
        WriteFooter(g_outputFile);
        fclose(g_outputFile);
        g_outputFile = NULL;
    }
    if (g_pDataDefs) {
        NatNet_FreeDescriptions(g_pDataDefs);
        g_pDataDefs = NULL;
    }

    return ErrorCode_OK;
}

/**
 * \brief [optional] called by NatNet with a list of automatically discovered
 * Motive instances on the network(s).
 *
 * \param pDiscoveredServer
 * \param pUserContext
 * \return
 */
void NATNET_CALLCONV ServerDiscoveredCallback(
    const sNatNetDiscoveredServer* pDiscoveredServer, void* pUserContext
) {
    char serverHotkey = '.';
    if (g_discoveredServers.size() < 9) {
        serverHotkey = static_cast<char>('1' + g_discoveredServers.size());
    }

    printf(
        "[%c] %s %d.%d.%d at %s ",
        serverHotkey,
        pDiscoveredServer->serverDescription.szHostApp,
        pDiscoveredServer->serverDescription.HostAppVersion[0],
        pDiscoveredServer->serverDescription.HostAppVersion[1],
        pDiscoveredServer->serverDescription.HostAppVersion[2],
        pDiscoveredServer->serverAddress
    );

    if (pDiscoveredServer->serverDescription.bConnectionInfoValid) {
        printf(
            "(%s)",
            pDiscoveredServer->serverDescription.ConnectionMulticast
                ? "multicast"
                : "unicast"
        );
    } else {
        printf(
            "(WARNING: Legacy server, could not auto-detect settings. "
            "Auto-connect may not work reliably.)"
        );
    }

    printf(" from %s\n", pDiscoveredServer->localAddress);

    g_discoveredServers.push_back(*pDiscoveredServer);
}

/**
 * \brief Establish a NatNet Client connection.
 *
 * \return
 */
int ConnectClient() {
    // Disconnect from any previous server (if connected)
    g_pClient->Disconnect();

    // Connect to NatNet server (e.g. Motive)
    int retCode = g_pClient->Connect(g_connectParams);
    if (retCode != ErrorCode_OK) {
        // Connection failed - print connection error code
        printf(
            "[SampleClinet] Unable to connect to server.  Error code: %d. "
            "Exiting.\n",
            retCode
        );
        return ErrorCode_Internal;
    } else {
        // Connection succeeded
        void* pResult;
        int nBytes = 0;
        ErrorCode ret = ErrorCode_OK;

        // example : print server info
        memset(&g_serverDescription, 0, sizeof(g_serverDescription));
        ret = g_pClient->GetServerDescription(&g_serverDescription);
        if (ret != ErrorCode_OK || !g_serverDescription.HostPresent) {
            printf(
                "[%s] Unable to connect to server. Host not present. "
                "Exiting.\n",
                CLIENT_NAME
            );
            return 1;
        }
        printf("\n[%s] Server application info:\n", CLIENT_NAME);
        printf(
            "Application: %s (ver. %d.%d.%d.%d)\n",
            g_serverDescription.szHostApp,
            g_serverDescription.HostAppVersion[0],
            g_serverDescription.HostAppVersion[1],
            g_serverDescription.HostAppVersion[2],
            g_serverDescription.HostAppVersion[3]
        );
        printf(
            "NatNet Version: %d.%d.%d.%d\n",
            g_serverDescription.NatNetVersion[0],
            g_serverDescription.NatNetVersion[1],
            g_serverDescription.NatNetVersion[2],
            g_serverDescription.NatNetVersion[3]
        );
        printf("Client IP:%s\n", g_connectParams.localAddress);
        printf("Server IP:%s\n", g_connectParams.serverAddress);
        printf("Server Name:%s\n", g_serverDescription.szHostComputerName);

        // example : get mocap frame rate
        ret = g_pClient->SendMessageAndWait("FrameRate", &pResult, &nBytes);
        if (ret == ErrorCode_OK) {
            float fRate = *((float*)pResult);
            printf("Mocap Framerate : %3.2f\n", fRate);
        } else {
            printf("Error getting frame rate.\n");
        }
    }

    return ErrorCode_OK;
}

/**
 * \brief Get the latest active assets list from Motive.
 *
 * \param printToConsole
 * \return
 */
bool UpdateDataDescriptions(bool printToConsole) {
    // release memory allocated by previous in previous GetDataDescriptionList()
    if (g_pDataDefs) {
        NatNet_FreeDescriptions(g_pDataDefs);
    }

    // Retrieve Data Descriptions from Motive
    LOG_INFO("Requesting data descriptions...");
    int iResult = g_pClient->GetDataDescriptionList(&g_pDataDefs);
    if (iResult != ErrorCode_OK || g_pDataDefs == NULL) {
        return false;
    } else {
        if (printToConsole) {
            LOG_INFO("Printing data descriptions.");
            PrintDataDescriptions(g_pDataDefs);
        }
    }

    UpdateDataToDescriptionMaps(g_pDataDefs);

    return true;
}

/**
 * Print data descriptions to std out.
 *
 * \param pDataDefs
 */
void PrintDataDescriptions(sDataDescriptions* pDataDefs) {
    if (pDataDefs == NULL) {
        LOG_ERROR("Found NULL pDataDefs.");
        return;
    }
    LOG_INFO("Received %d Data Descriptions:\n", pDataDefs->nDataDescriptions);
    for (int i = 0; i < pDataDefs->nDataDescriptions; i++) {
        printf(
            "Data Description # %d (type=%d)\n",
            i,
            pDataDefs->arrDataDescriptions[i].type
        );
        if (pDataDefs->arrDataDescriptions[i].type == Descriptor_MarkerSet) {
            // MarkerSet
            sMarkerSetDescription* pMS =
                pDataDefs->arrDataDescriptions[i].Data.MarkerSetDescription;
            printf("MarkerSet Name : %s\n", pMS->szName);
            for (int i = 0; i < pMS->nMarkers; i++)
                printf("%s\n", pMS->szMarkerNames[i]);

        } else if (pDataDefs->arrDataDescriptions[i].type ==
                   Descriptor_RigidBody) {
            // RigidBody
            sRigidBodyDescription* pRB =
                pDataDefs->arrDataDescriptions[i].Data.RigidBodyDescription;
            printf("RigidBody Name : %s\n", pRB->szName);
            printf("RigidBody ID : %d\n", pRB->ID);
            printf("RigidBody Parent ID : %d\n", pRB->parentID);
            printf(
                "Parent Offset : %3.2f,%3.2f,%3.2f\n",
                pRB->offsetx,
                pRB->offsety,
                pRB->offsetz
            );

            if (pRB->MarkerPositions != NULL &&
                pRB->MarkerRequiredLabels != NULL) {
                for (int markerIdx = 0; markerIdx < pRB->nMarkers;
                     ++markerIdx) {
                    const MarkerData& markerPosition =
                        pRB->MarkerPositions[markerIdx];
                    const int markerRequiredLabel =
                        pRB->MarkerRequiredLabels[markerIdx];

                    printf("\tMarker #%d:\n", markerIdx);
                    printf(
                        "\t\tPosition: %.2f, %.2f, %.2f\n",
                        markerPosition[0],
                        markerPosition[1],
                        markerPosition[2]
                    );

                    if (markerRequiredLabel != 0) {
                        printf(
                            "\t\tRequired active label: %d\n",
                            markerRequiredLabel
                        );
                    }
                }
            }
        } else if (pDataDefs->arrDataDescriptions[i].type ==
                   Descriptor_Skeleton) {
            // Skeleton
            sSkeletonDescription* pSK =
                pDataDefs->arrDataDescriptions[i].Data.SkeletonDescription;
            printf("Skeleton Name : %s\n", pSK->szName);
            printf("Skeleton ID : %d\n", pSK->skeletonID);
            printf("RigidBody (Bone) Count : %d\n", pSK->nRigidBodies);
            for (int j = 0; j < pSK->nRigidBodies; j++) {
                sRigidBodyDescription* pRB = &pSK->RigidBodies[j];
                printf("  RigidBody Name : %s\n", pRB->szName);
                printf("  RigidBody ID : %d\n", pRB->ID);
                printf("  RigidBody Parent ID : %d\n", pRB->parentID);
                printf(
                    "  Parent Offset : %3.2f,%3.2f,%3.2f\n",
                    pRB->offsetx,
                    pRB->offsety,
                    pRB->offsetz
                );
            }
        } else if (pDataDefs->arrDataDescriptions[i].type == Descriptor_Asset) {
            // Trained Markerset
            sAssetDescription* pAsset =
                pDataDefs->arrDataDescriptions[i].Data.AssetDescription;
            printf("Trained Markerset Name : %s\n", pAsset->szName);
            printf("Asset ID : %d\n", pAsset->AssetID);

            // Trained Markerset Rigid Bodies
            printf(
                "Trained Markerset RigidBody (Bone) Count : %d\n",
                pAsset->nRigidBodies
            );
            for (int j = 0; j < pAsset->nRigidBodies; j++) {
                sRigidBodyDescription* pRB = &pAsset->RigidBodies[j];
                printf("  RigidBody Name : %s\n", pRB->szName);
                printf("  RigidBody ID : %d\n", pRB->ID);
                printf("  RigidBody Parent ID : %d\n", pRB->parentID);
                printf(
                    "  Parent Offset : %3.2f,%3.2f,%3.2f\n",
                    pRB->offsetx,
                    pRB->offsety,
                    pRB->offsetz
                );
            }

            // Trained Markerset Markers
            printf("Trained Markerset Marker Count : %d\n", pAsset->nMarkers);
            for (int j = 0; j < pAsset->nMarkers; j++) {
                sMarkerDescription marker = pAsset->Markers[j];
                int modelID, markerID;
                NatNet_DecodeID(marker.ID, &modelID, &markerID);
                printf("  Marker Name : %s\n", marker.szName);
                printf("  Marker ID   : %d\n", markerID);
                printf("  Marker Params : ");
                printfBits(marker.params, sizeof(marker.params) * 8);
            }
        } else if (pDataDefs->arrDataDescriptions[i].type ==
                   Descriptor_ForcePlate) {
            // Force Plate
            sForcePlateDescription* pFP =
                pDataDefs->arrDataDescriptions[i].Data.ForcePlateDescription;
            printf("Force Plate ID : %d\n", pFP->ID);
            printf("Force Plate Serial : %s\n", pFP->strSerialNo);
            printf("Force Plate Width : %3.2f\n", pFP->fWidth);
            printf("Force Plate Length : %3.2f\n", pFP->fLength);
            printf(
                "Force Plate Electrical Center Offset (%3.3f, %3.3f, %3.3f)\n",
                pFP->fOriginX,
                pFP->fOriginY,
                pFP->fOriginZ
            );
            for (int iCorner = 0; iCorner < 4; iCorner++)
                printf(
                    "Force Plate Corner %d : (%3.4f, %3.4f, %3.4f)\n",
                    iCorner,
                    pFP->fCorners[iCorner][0],
                    pFP->fCorners[iCorner][1],
                    pFP->fCorners[iCorner][2]
                );
            printf("Force Plate Type : %d\n", pFP->iPlateType);
            printf("Force Plate Data Type : %d\n", pFP->iChannelDataType);
            printf("Force Plate Channel Count : %d\n", pFP->nChannels);
            for (int iChannel = 0; iChannel < pFP->nChannels; iChannel++)
                printf(
                    "\tChannel %d : %s\n",
                    iChannel,
                    pFP->szChannelNames[iChannel]
                );
        } else if (pDataDefs->arrDataDescriptions[i].type ==
                   Descriptor_Device) {
            // Peripheral Device
            sDeviceDescription* pDevice =
                pDataDefs->arrDataDescriptions[i].Data.DeviceDescription;
            printf("Device Name : %s\n", pDevice->strName);
            printf("Device Serial : %s\n", pDevice->strSerialNo);
            printf("Device ID : %d\n", pDevice->ID);
            printf("Device Channel Count : %d\n", pDevice->nChannels);
            for (int iChannel = 0; iChannel < pDevice->nChannels; iChannel++)
                printf(
                    "\tChannel %d : %s\n",
                    iChannel,
                    pDevice->szChannelNames[iChannel]
                );
        } else if (pDataDefs->arrDataDescriptions[i].type ==
                   Descriptor_Camera) {
            // Camera
            sCameraDescription* pCamera =
                pDataDefs->arrDataDescriptions[i].Data.CameraDescription;
            printf("Camera Name : %s\n", pCamera->strName);
            printf(
                "Camera Position (%3.2f, %3.2f, %3.2f)\n",
                pCamera->x,
                pCamera->y,
                pCamera->z
            );
            printf(
                "Camera Orientation (%3.2f, %3.2f, %3.2f, %3.2f)\n",
                pCamera->qx,
                pCamera->qy,
                pCamera->qz,
                pCamera->qw
            );
        } else {
            // Unknown
            printf("Unknown data type.\n");
        }
    }
}

/**
 * Update maps whenever the asset list in Motive has changed (as indicated in
 * the data packet's TrackedModelsChanged bit)
 *
 * \param pDataDefs
 */
void UpdateDataToDescriptionMaps(sDataDescriptions* pDataDefs) {
    LOG_DEBUG("Updating data to description maps...");
    g_AssetIDtoAssetDescriptionOrder.clear();
    g_AssetIDtoAssetName.clear();
    int assetID = 0;
    std::string assetName = "";
    int index = 0;
    int cameraIndex = 0;

    if (pDataDefs == nullptr || pDataDefs->nDataDescriptions <= 0) return;

    for (int i = 0; i < pDataDefs->nDataDescriptions; i++) {
        assetID = -1;
        assetName = "";

        if (pDataDefs->arrDataDescriptions[i].type == Descriptor_RigidBody) {
            sRigidBodyDescription* pRB =
                pDataDefs->arrDataDescriptions[i].Data.RigidBodyDescription;
            assetID = pRB->ID;
            assetName = std::string(pRB->szName);
        } else if (pDataDefs->arrDataDescriptions[i].type ==
                   Descriptor_Skeleton) {
            sSkeletonDescription* pSK =
                pDataDefs->arrDataDescriptions[i].Data.SkeletonDescription;
            assetID = pSK->skeletonID;
            assetName = std::string(pSK->szName);

            // Add individual bones
            // skip for now since id could clash with non-skeleton RigidBody ids
            // in our RigidBody lookup table
            /*
            if (insertResult.second == true)
            {
                for (int j = 0; j < pSK->nRigidBodies; j++)
                {
                    // Note:
                    // In the DataCallback packet (sFrameOfMocapData) skeleton
            bones (rigid bodies) ids are of the form:
                    //   parent skeleton ID   : high word (upper 16 bits of int)
                    //   rigid body id        : low word  (lower 16 bits of int)
                    //
                    // In DataDescriptions packet (sDataDescriptions) they are
            not, so apply the data id format here
                    // for correct lookup during data callback
                    std::pair<std::map<int, std::string>::iterator, bool>
            insertBoneResult; sRigidBodyDescription rb = pSK->RigidBodies[j];
                    int id = (rb.parentID << 16) | rb.ID;
                    std::string skeletonBoneName = string(pSK->szName) + (":") +
            string(rb.szName) + string(pSK->szName); insertBoneResult =
            g_AssetIDtoAssetName.insert(id, skeletonBoneName);
                }
            }
            */
        } else if (pDataDefs->arrDataDescriptions[i].type ==
                   Descriptor_MarkerSet) {
            // Skip markersets for now as they dont have unique id's, but do
            // increase the index as they are in the data packet
            index++;
            continue;
            /*
            sMarkerSetDescription* pDesc =
            pDataDefs->arrDataDescriptions[i].Data.MarkerSetDescription; assetID
            = index; assetName = pDesc->szName;
            */
        }

        else if (pDataDefs->arrDataDescriptions[i].type ==
                 Descriptor_ForcePlate) {
            sForcePlateDescription* pDesc =
                pDataDefs->arrDataDescriptions[i].Data.ForcePlateDescription;
            assetID = pDesc->ID;
            assetName = pDesc->strSerialNo;
        } else if (pDataDefs->arrDataDescriptions[i].type ==
                   Descriptor_Device) {
            sDeviceDescription* pDesc =
                pDataDefs->arrDataDescriptions[i].Data.DeviceDescription;
            assetID = pDesc->ID;
            assetName = std::string(pDesc->strName);
        } else if (pDataDefs->arrDataDescriptions[i].type ==
                   Descriptor_Camera) {
            // skip cameras as they are not in the data packet
            continue;
        } else if (pDataDefs->arrDataDescriptions[i].type == Descriptor_Asset) {
            sAssetDescription* pDesc =
                pDataDefs->arrDataDescriptions[i].Data.AssetDescription;
            assetID = pDesc->AssetID;
            assetName = std::string(pDesc->szName);
        }

        if (assetID == -1) {
            printf(
                "\n[%s] Warning : Unknown data type in description "
                "list : %d\n",
                pDataDefs->arrDataDescriptions[i].type,
                CLIENT_NAME
            );
        } else {
            // Add to Asset ID to Asset Name map
            std::pair<std::map<int, std::string>::iterator, bool> insertResult;
            insertResult = g_AssetIDtoAssetName.insert(
                std::pair<int, std::string>(assetID, assetName)
            );
            if (insertResult.second == false) {
                printf(
                    "\n[%s] Warning : Duplicate asset ID already in "
                    "Name map (Existing:%d,%s\tNew:%d,%s\n)",
                    insertResult.first->first,
                    insertResult.first->second.c_str(),
                    assetID,
                    assetName.c_str(),
                    CLIENT_NAME
                );
            }
        }

        // Add to Asset ID to Asset Description Order map
        if (assetID != -1) {
            std::pair<std::map<int, int>::iterator, bool> insertResult;
            insertResult = g_AssetIDtoAssetDescriptionOrder.insert(
                std::pair<int, int>(assetID, index++)
            );
            if (insertResult.second == false) {
                printf(
                    "\n[%s] Warning : Duplicate asset ID already in "
                    "Order map (ID:%d\tOrder:%d\n)",
                    insertResult.first->first,
                    insertResult.first->second,
                    CLIENT_NAME
                );
            }
        }
    }
}

/**
 * Send pose to LoT
 *
 */
int send_pose(
    int32_t rigidbody_id, int send_fd, struct sockaddr_in* send_addr
) {
    int status = EXIT_SUCCESS;
    // Add data from the network queue into our display queue in order to
    // quickly free up access to the network queue.
    std::deque<MocapFrameWrapper> displayQueue;
    if (gNetworkQueueMutex.try_lock_for(std::chrono::milliseconds(5))) {
        for (MocapFrameWrapper f : gNetworkQueue) {
            displayQueue.push_back(f);
        }

        // Release all frames in network queue
        gNetworkQueue.clear();
        gNetworkQueueMutex.unlock();
    }

    // Now we can take our time displaying our data without
    // worrying about interfering with the network processing queue.
    for (MocapFrameWrapper f : displayQueue) {
        sFrameOfMocapData* data = f.data.get();

        int32_t index = -1;
        for (size_t i = 0; i < data->nRigidBodies; ++i) {
            if (data->RigidBodies[i].ID == rigidbody_id) {
                index = i;
                break;
            }
        }

        if (index == -1) {
            LOG_WARN("Unable to find rigidbody with ID %d", rigidbody_id);
            break;
        }
        // params
        // 0x01 : bool, rigid body was successfully tracked in this frame
        bool bTrackingValid = data->RigidBodies[index].params & 0x01;
        int streamingID = data->RigidBodies[index].ID;
        Pose pose = {};
        pose.frame = (uint32_t)data->iFrame;
        pose.position.x = data->RigidBodies[index].x;
        pose.position.y = data->RigidBodies[index].y;
        pose.position.z = data->RigidBodies[index].z;
        pose.rotation.x = data->RigidBodies[index].qx;
        pose.rotation.y = data->RigidBodies[index].qy;
        pose.rotation.z = data->RigidBodies[index].qz;
        pose.rotation.w = data->RigidBodies[index].qw;

        if (g_outputFile && LOG_LEVEL <= 1) {
            fprintf(
                g_outputFile,
                POSE_PRINT_FORMAT,
                pose.frame,
                pose.position.x,
                pose.position.y,
                pose.position.z,
                pose.rotation.x,
                pose.rotation.y,
                pose.rotation.z,
                pose.rotation.w
            );
        }
        LOG_DEBUG(
            POSE_PRINT_FORMAT,
            pose.frame,
            pose.position.x,
            pose.position.y,
            pose.position.z,
            pose.rotation.x,
            pose.rotation.y,
            pose.rotation.z,
            pose.rotation.w
        );
        ssize_t send_bytes = sendto(
            send_fd,
            &pose,
            sizeof(Pose),
            0,
            (const struct sockaddr*)send_addr,
            sizeof(*send_addr)
        );
        if (send_bytes < 0) {
            LOG_ERROR("Failed to send pose packet");
            status = EXIT_FAILURE;
        }
        if (send_bytes < sizeof(Pose)) {
            LOG_WARN(
                "Expected to send %d bytes, only sent %d",
                sizeof(Pose),
                send_bytes
            );
        }
    }

    // Release all frames (and frame data) in the display queue
    for (MocapFrameWrapper f : displayQueue) {
        NatNet_FreeFrame(f.data.get());
    }
    displayQueue.clear();
    return status;
}

/**
 * DataHandler is called by NatNet on a separate network processing thread
 * when a frame of mocap data is available
 *
 * \param data
 * \param pUserData
 * \return
 */
void NATNET_CALLCONV DataHandler(sFrameOfMocapData* data, void* pUserData) {
    NatNetClient* pClient = (NatNetClient*)pUserData;
    if (!pClient) return;

    // Note : This function is called every 1 / mocap rate ( e.g. 100 fps =
    // every 10 msecs ) We don't want to do too much here and cause the network
    // processing thread to get behind, so let's just safely add this frame to
    // our shared  'network' frame queue and return.

    // Note : The 'data' ptr passed in is managed by NatNet and cannot be used
    // outside this function. Since we are keeping the data, we need to make a
    // copy of it.
    std::shared_ptr<sFrameOfMocapData> pDataCopy =
        std::make_shared<sFrameOfMocapData>();
    NatNet_CopyFrame(data, pDataCopy.get());

    MocapFrameWrapper f;
    f.data = pDataCopy;
    f.clientLatencyMillisec =
        pClient->SecondsSinceHostTimestamp(data->CameraMidExposureTimestamp) *
        1000.0;
    f.transitLatencyMillisec =
        pClient->SecondsSinceHostTimestamp(data->TransmitTimestamp) * 1000.0;

    if (gNetworkQueueMutex.try_lock_for(std::chrono::milliseconds(5))) {
        gNetworkQueue.push_back(f);

        // Maintain a cap on the queue size, removing oldest as necessary
        while ((int)gNetworkQueue.size() > kMaxQueueSize) {
            f = gNetworkQueue.front();
            NatNet_FreeFrame(f.data.get());
            gNetworkQueue.pop_front();
        }
        gNetworkQueueMutex.unlock();
    } else {
        // Unable to lock the frame queue and we chose not to wait - drop the
        // frame and notify
        NatNet_FreeFrame(pDataCopy.get());
        printf("\nFrame dropped (Frame : %d)\n", f.data->iFrame);
    }

    return;
}

/**
 * MessageHandler receives NatNet error/debug messages.
 *
 * \param msgType
 * \param msg
 * \return
 */
void NATNET_CALLCONV MessageHandler(Verbosity msgType, const char* msg) {
    // Optional: Filter out debug messages
    if (msgType < Verbosity_Info) {
        return;
    }

    printf("\n[NatNetLib]");

    switch (msgType) {
        case Verbosity_Debug:
            printf(" [DEBUG]");
            break;
        case Verbosity_Info:
            printf("  [INFO]");
            break;
        case Verbosity_Warning:
            printf("  [WARN]");
            break;
        case Verbosity_Error:
            printf(" [ERROR]");
            break;
        default:
            printf(" [?????]");
            break;
    }

    printf(": %s\n", msg);
}

/**
 * Write header to output file.
 *
 * \param fp
 * \param pBodyDefs
 */
void WriteHeader(FILE* fp, sDataDescriptions* pBodyDefs) {
    int i = 0;

    // For now, lets just write markerset data
    if (pBodyDefs->arrDataDescriptions[0].type != Descriptor_MarkerSet) return;

    sMarkerSetDescription* pMS =
        pBodyDefs->arrDataDescriptions[0].Data.MarkerSetDescription;

    fprintf(fp, "<MarkerSet>\n\n");
    fprintf(fp, "<Name>\n%s\n</Name>\n\n", pMS->szName);

    fprintf(fp, "<Markers>\n");
    for (i = 0; i < pMS->nMarkers; i++) {
        fprintf(fp, "%s\n", pMS->szMarkerNames[i]);
    }
    fprintf(fp, "</Markers>\n\n");

    fprintf(fp, "<Data>\n");
    fprintf(fp, "Frame#\t");
    for (i = 0; i < pMS->nMarkers; i++) {
        fprintf(fp, "M%dX\tM%dY\tM%dZ\t", i, i, i);
    }
    fprintf(fp, "\n");
}

/**
 * Write frame of data to output file.
 *
 * \param fp
 * \param data
 */
void WriteFrame(FILE* fp, sFrameOfMocapData* data) {
    fprintf(fp, "%d", data->iFrame);
    for (int i = 0; i < data->MocapData->nMarkers; i++) {
        fprintf(
            fp,
            "\t%.5f\t%.5f\t%.5f",
            data->MocapData->Markers[i][0],
            data->MocapData->Markers[i][1],
            data->MocapData->Markers[i][2]
        );
    }
    fprintf(fp, "\n");
}

/**
 * Write footer to output file.
 *
 * \param fp Output file pointer
 */
void WriteFooter(FILE* fp) {
    fprintf(fp, "</Data>\n\n");
    fprintf(fp, "</MarkerSet>\n");
}
