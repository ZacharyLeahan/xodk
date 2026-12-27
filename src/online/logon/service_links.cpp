// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The associations an established sign-in holds for services that its own association does not carry
// (online/logon/logon.h): the services of a service ticket other than the one the sign-in's association was made
// with, and every service of a sign-in without users, which makes no association of its own. Such an association is
// idle until the first packet goes to one of its services. That packet waits while the ordinary key exchange runs
// with the service's gateway, under the service's ticket and as an association that is not the sign-in's (no users'
// presence travels on it, and a challenge in the response is not looked at), and goes out first once the response
// has come. Established, it sends a pulse that acknowledges nothing when it sent nothing for a pulse period, and is
// lost when the gateway is silent for the loss time-out, deletes it, or never answered the exchange. Its loss ends
// the connections on it and nothing else: the sign-in stands, and ConnectService makes the association idle again for
// the next request.

#include "online/logon/logon.h"

#include <algorithm>

namespace xodk::online::logon {

namespace {

constexpr Milliseconds EXCHANGE_REPEAT_PERIOD{gateway::EXCHANGE_REPEAT_PERIOD_SECONDS * 1000};
constexpr uint32_t EXCHANGE_SENDS = gateway::EXCHANGE_REPEAT_COUNT + 1;

// The low bits of a user's flags that travel in the key exchange.
constexpr uint32_t USER_SLOT_FLAGS = 0x1F;

// A period the gateway named in seconds, or the one that holds when it named none.
Milliseconds GetNamedPeriod(uint16_t namedSeconds, uint32_t defaultSeconds)
{
    return std::chrono::seconds(namedSeconds != 0 ? namedSeconds : defaultSeconds);
}

}  // namespace

const char *DescribeServiceLink(ServiceLink link)
{
    switch (link) {
    case ServiceLink::NONE:
        return "not reachable";
    case ServiceLink::SIGN_IN:
        return "on the sign-in's association";
    case ServiceLink::IDLE:
        return "idle";
    case ServiceLink::CONNECTING:
        return "key exchange under way";
    case ServiceLink::ESTABLISHED:
        return "established";
    case ServiceLink::LOST:
        return "lost";
    }
    return "unknown";
}

// --- Opening and closing

// The user slots of a key exchange: a byte for each controller port in use, zeros for a sign-in without users.
gateway::UserSlots Logon::MakeUserSlots() const
{
    gateway::UserSlots slots{};
    for (size_t port = 0; port < PORT_COUNT; port++) {
        if (users[port].userId != 0)
            slots[port] = gateway::MakeUserSlot(static_cast<uint8_t>(users[port].userFlags & USER_SLOT_FLAGS), chainPositions[port]);
    }
    return slots;
}

// The sign-in is established: every service ticket but the one of the sign-in's own association gets an idle
// association, and every granted service can be sent packets.
void Logon::OpenServiceLinks()
{
    for (size_t group = 0; group < SERVICE_GROUPS; group++) {
        links[group] = Link{};
        if (!hasServiceTicket[group] || (hasGatewayGroup && group == gatewayGroup))
            continue;
        links[group].state = ServiceLink::IDLE;
        links[group].endpoint = Endpoint{serviceTickets[group].gatewayAddress, gateway::GATEWAY_PORT};
    }
    for (size_t index = 0; index < serviceCount; index++) {
        ServiceInfo &service = services[index];
        service.reachable = service.state == ServiceState::GRANTED && FindGrantingGroup(service.serviceId) != SERVICE_GROUPS;
    }
}

// Ends every association of the services' own: an established one is told with a delete message, and the keys are
// forgotten.
void Logon::CloseServiceLinks()
{
    for (Link &link : links) {
        if (link.state == ServiceLink::ESTABLISHED) {
            std::array<std::byte, gateway::MESSAGE_HEADER_BYTES + sizeof(uint32_t)> message;
            size_t size = 0;
            if (gateway::BuildDeleteMessage(gateway::DELETE_REASON_CLOSED, message, &size) == gateway::Result::SUCCESS)
                SendLinkMessage(&link, std::span(message).first(size));
        }
        link = Link{};
    }
    for (size_t index = 0; index < serviceCount; index++) {
        if (!hasAssociation || !hasGatewayGroup || FindGrantingGroup(services[index].serviceId) != gatewayGroup)
            services[index].reachable = false;
    }
}

// True while an association of the services' own has datagrams to exchange: its key exchange is to start or runs, or
// it is established.
bool Logon::HasActiveServiceLink() const
{
    return std::ranges::any_of(links, [](const Link &link) {
        return link.state == ServiceLink::CONNECTING || link.state == ServiceLink::ESTABLISHED;
    });
}

// True while a key exchange of such an association waits for its response.
bool Logon::HasLinkExchange() const
{
    return std::ranges::any_of(links, [](const Link &link) {
        return link.state == ServiceLink::CONNECTING && !link.needsPublicValue;
    });
}

// The group whose own association carries the service, or SERVICE_GROUPS: the sign-in is not established, the
// service was not granted, or it travels on the sign-in's association.
size_t Logon::FindLinkGroup(uint32_t serviceId) const
{
    if (phase != Phase::ESTABLISHED)
        return SERVICE_GROUPS;
    size_t group = FindGrantingGroup(serviceId);
    if (group == SERVICE_GROUPS || links[group].state == ServiceLink::NONE)
        return SERVICE_GROUPS;
    return group;
}

// --- What a caller does with a service

ServiceLink Logon::GetServiceLink(uint32_t serviceId) const
{
    size_t group = FindGrantingGroup(serviceId);
    if (group == SERVICE_GROUPS)
        return ServiceLink::NONE;
    if (hasAssociation && hasGatewayGroup && group == gatewayGroup)
        return ServiceLink::SIGN_IN;
    group = FindLinkGroup(serviceId);
    return group == SERVICE_GROUPS ? ServiceLink::NONE : links[group].state;
}

gateway::Result Logon::SendServicePacket(uint32_t serviceId, const gateway::PacketContent &content)
{
    ServiceLink reached = GetServiceLink(serviceId);
    if (reached == ServiceLink::SIGN_IN)
        return SendPacket(content);
    if (reached == ServiceLink::NONE || reached == ServiceLink::LOST)
        return gateway::Result::INVALID_PARAMETER;
    Link &link = links[FindLinkGroup(serviceId)];
    if (reached == ServiceLink::ESTABLISHED)
        return SendLinkPacket(&link, content);
    // The first packet starts the key exchange, at the sign-in's next step, and waits for it.
    if (reached == ServiceLink::IDLE) {
        link.state = ServiceLink::CONNECTING;
        link.needsPublicValue = true;
    }
    if (!link.hasQueued && content.data.size() <= link.queuedData.size() && content.voice.empty()) {
        link.queued = content;
        std::copy(content.data.begin(), content.data.end(), link.queuedData.begin());
        link.queued.data = std::span(link.queuedData).first(content.data.size());
        link.hasQueued = true;
    }
    return gateway::Result::SUCCESS;
}

void Logon::ConnectService(uint32_t serviceId)
{
    size_t group = FindLinkGroup(serviceId);
    if (group == SERVICE_GROUPS || links[group].state != ServiceLink::LOST)
        return;
    Endpoint endpoint = links[group].endpoint;
    links[group] = Link{};
    links[group].state = ServiceLink::IDLE;
    links[group].endpoint = endpoint;
}

uint32_t Logon::GetServiceExchangeCount() const
{
    return serviceExchangeCount;
}

// --- Packets on an association

gateway::Result Logon::SendLinkPacket(Link *link, const gateway::PacketContent &content)
{
    size_t size = 0;
    gateway::Result sealed = gateway::SealPacket(link->association.keys.initiatorToResponder, link->association.cipher,
                                                 link->association.responderIndex, link->sequenceNumber, content, sendBuffer, &size);
    if (sealed != gateway::Result::SUCCESS)
        return sealed;
    link->sequenceNumber++;
    static_cast<void>(interfaces.transport->Send(gateway::GATEWAY_PORT, link->endpoint, std::span(sendBuffer).first(size)));
    gatewayDatagramCount++;
    link->lastSent = currentTime;
    return gateway::Result::SUCCESS;
}

void Logon::SendLinkMessage(Link *link, std::span<const std::byte> message)
{
    gateway::PacketContent content;
    content.transport = gateway::Transport::INTERNAL;
    content.data = message;
    // A message that cannot be sealed is one more lost datagram.
    static_cast<void>(SendLinkPacket(link, content));
}

// The association is lost: its keys and the packet that waited are forgotten, and it stays lost until ConnectService.
void Logon::LoseLink(Link *link, bool tellGateway)
{
    if (tellGateway && link->state == ServiceLink::ESTABLISHED) {
        std::array<std::byte, gateway::MESSAGE_HEADER_BYTES + sizeof(uint32_t)> message;
        size_t size = 0;
        if (gateway::BuildDeleteMessage(gateway::DELETE_REASON_CLOSED, message, &size) == gateway::Result::SUCCESS)
            SendLinkMessage(link, std::span(message).first(size));
    }
    Endpoint endpoint = link->endpoint;
    *link = Link{};
    link->state = ServiceLink::LOST;
    link->endpoint = endpoint;
}

// --- The key exchange and the association's upkeep

// One step of every association of the services' own, each frame of an established sign-in.
void Logon::UpdateServiceLinks(Milliseconds now)
{
    for (size_t group = 0; group < SERVICE_GROUPS; group++) {
        Link &link = links[group];
        if (link.state == ServiceLink::CONNECTING && link.needsPublicValue) {
            // One computation runs at a time: an exchange that finds another one's under way starts a step later.
            if (work.step != Waiting::NONE || (work.waiting & (WORK_COMPUTE_PUBLIC_VALUE | WORK_CHECK_RESPONSE)) != 0)
                continue;
            interfaces.environment->FillRandom(link.privateValue);
            work.privateValue = link.privateValue;
            work.linkGroup = group;
            NoteSlowWork(WORK_COMPUTE_PUBLIC_VALUE, Waiting::SERVICE_PUBLIC_VALUE);
            continue;
        }
        if (link.state == ServiceLink::CONNECTING) {
            if (now < link.nextStep)
                continue;
            // The initiator message, repeated like the sign-in's own; a gateway that never answers loses the association.
            size_t size = 0;
            if (link.sends >= EXCHANGE_SENDS || !BuildExchangeMessage(group, link.initiator, &link.times, &link.timeCount, &size)) {
                LoseLink(&link, false);
                continue;
            }
            static_cast<void>(interfaces.transport->Send(gateway::GATEWAY_PORT, link.endpoint, std::span(sendBuffer).first(size)));
            gatewayDatagramCount++;
            link.sends++;
            link.nextStep = now + EXCHANGE_REPEAT_PERIOD;
            continue;
        }
        if (link.state != ServiceLink::ESTABLISHED)
            continue;
        const gateway::ConsoleDescription &console = link.association.console;
        if (now - link.lastReceived >= GetNamedPeriod(console.lossTimeoutSeconds, gateway::DEFAULT_LOSS_TIMEOUT_SECONDS)) {
            LoseLink(&link, true);
            continue;
        }
        // A pulse that acknowledges nothing and carries no state, when nothing at all was sent for a pulse period.
        Milliseconds period = GetNamedPeriod(console.pulsePeriodSeconds, gateway::DEFAULT_PULSE_PERIOD_SECONDS);
        if (now - link.lastPulse < period || now - link.lastSent < period)
            continue;
        std::array<std::byte, gateway::MAXIMUM_PRESENCE_PULSE_BYTES> pulse;
        size_t size = 0;
        if (gateway::BuildPresencePulse(0, {}, pulse, &size) == gateway::Result::SUCCESS)
            SendLinkMessage(&link, std::span(pulse).first(size));
        link.lastPulse = now;
    }
}

// The console's public value for an association's exchange is computed: the exchange's fields are made and its first
// message goes out. Without the value the association is lost.
void Logon::StartLinkExchange(size_t group, Milliseconds now)
{
    Link &link = links[group];
    if (phase != Phase::ESTABLISHED || link.state != ServiceLink::CONNECTING || !link.needsPublicValue)
        return;
    if (!work.hasPublicValue) {
        LoseLink(&link, false);
        return;
    }
    link.needsPublicValue = false;
    link.initiator = gateway::InitiatorFields{};
    link.initiator.publicValue = work.publicValue;
    // The console's index: a zero byte, a 16-bit counter that is never 0, and the association's slot.
    std::array<std::byte, 2> counter{};
    while (counter[0] == std::byte{0} && counter[1] == std::byte{0})
        interfaces.environment->FillRandom(counter);
    link.initiator.initiatorIndex = {std::byte{0}, counter[0], counter[1], static_cast<std::byte>(FIRST_SERVICE_INDEX_SLOT + group)};
    interfaces.environment->FillRandom(link.initiator.initiatorNonce);
    link.initiator.userSlots = MakeUserSlots();
    link.timeCount = 0;
    link.sends = 0;
    link.nextStep = now;
    serviceExchangeCount++;
    UpdateServiceLinks(now);
}

// A response to an association's exchange, checked: one that checks out establishes the association, and the packet
// that started the exchange goes out; with none an empty pulse tells the gateway that the exchange completed.
void Logon::ApplyLinkResponse(size_t group, gateway::Result completed, const gateway::Association &established, Milliseconds now)
{
    Link &link = links[group];
    if (phase != Phase::ESTABLISHED || link.state != ServiceLink::CONNECTING || link.needsPublicValue || completed != gateway::Result::SUCCESS)
        return;
    link.privateValue.fill(std::byte{0});
    link.association = established;
    link.state = ServiceLink::ESTABLISHED;
    link.window = gateway::ReplayWindow{};
    link.sequenceNumber = 1;
    link.lastReceived = now;
    link.lastSent = now;
    link.lastPulse = now;
    if (link.hasQueued) {
        link.hasQueued = false;
        static_cast<void>(SendLinkPacket(&link, link.queued));
        return;
    }
    std::array<std::byte, gateway::MESSAGE_HEADER_BYTES> pulse;
    size_t pulseBytes = 0;
    if (gateway::BuildPulse(pulse, &pulseBytes) == gateway::Result::SUCCESS)
        SendLinkMessage(&link, std::span(pulse).first(pulseBytes));
}

// A datagram on the gateway's port: true when it belongs to an association of the services' own, whatever became of
// it. A response to an exchange under way establishes its association; a packet that opens shows that the gateway is
// alive, a delete message in it loses the association, and a packet for a service goes to the packet handler.
bool Logon::HandleLinkDatagram(std::span<const std::byte> datagram, const gateway::DatagramHeader &header, Milliseconds now)
{
    if (header.kind == gateway::DatagramKind::KEY_EXCHANGE) {
        if (!IsGatewayResponse(datagram))
            return false;
        for (size_t group = 0; group < SERVICE_GROUPS; group++) {
            Link &link = links[group];
            if (link.state != ServiceLink::CONNECTING || link.needsPublicValue)
                continue;
            std::span<const uint64_t> times = std::span(link.times).first(std::min(link.timeCount, REQUEST_TIMES));
            gateway::Association established;
            gateway::Result completed = CheckExchangeResponse(datagram, group, link.initiator, times, link.privateValue, &established);
            if (completed != gateway::Result::SUCCESS)
                continue;
            ApplyLinkResponse(group, completed, established, now);
            return true;
        }
        return false;
    }
    if (header.kind != gateway::DatagramKind::PROTECTED)
        return false;
    for (Link &link : links) {
        if (link.state != ServiceLink::ESTABLISHED || header.index != link.initiator.initiatorIndex)
            continue;
        gateway::OpenedPacket packet;
        if (gateway::OpenPacket(link.association.keys.responderToInitiator, link.association.cipher, &link.window, datagram, plainBuffer, &packet) !=
            gateway::Result::SUCCESS)
            return true;
        link.lastReceived = now;
        if (packet.content.transport != gateway::Transport::INTERNAL) {
            if (packetHandler != nullptr)
                packetHandler->HandlePacket(packet);
            return true;
        }
        // Of the gateway's own messages only a delete counts here: the gateway has dropped the association already.
        gateway::ControlMessage message;
        if (gateway::ParseControlMessage(packet.content.data, &message) == gateway::Result::SUCCESS && message.type == gateway::MESSAGE_DELETE)
            LoseLink(&link, false);
        return true;
    }
    return false;
}

}  // namespace xodk::online::logon
