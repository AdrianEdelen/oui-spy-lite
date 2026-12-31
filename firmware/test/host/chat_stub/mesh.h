// chat_svc_test's mesh (the test plays the radio): what chat.cpp asks of mesh.h.
#pragma once
#include <cstdint>
void meshHoldRadio(uint32_t ms);
void meshSelfId(uint8_t out[3]);
int8_t meshRxRssi();
bool meshSendChat(const uint8_t *body, uint8_t len, uint8_t ttl = 4);
bool meshDirectRange(const uint8_t *id, uint32_t withinMs);
bool meshNodeHeard(const uint8_t *id, uint32_t withinMs);
uint8_t meshNodeCount();
void meshOnChat(const uint8_t *nodeId, const uint8_t *body, uint8_t len);
void meshOnPeerRestart(const uint8_t *nodeId);
