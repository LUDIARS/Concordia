const PREFIX = "hideout-";

export function hideoutChannelName(requestId: string): string {
  return `${PREFIX}${requestId}`;
}

export function hideoutRequestId(channelName: string): string | null {
  const id = channelName.slice(PREFIX.length);
  return channelName.startsWith(PREFIX) && /^\d{17,20}$/.test(id) ? id : null;
}
