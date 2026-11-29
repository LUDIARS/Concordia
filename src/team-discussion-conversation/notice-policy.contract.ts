export default {
  post(value: boolean, teamId: string, sourceOwner: string | null, noticeOwner: string | null, runtimeOwnsTeam: boolean): boolean {
    const expectedOwner = runtimeOwnsTeam ? teamId : null;
    return value === (expectedOwner !== null && sourceOwner === expectedOwner && noticeOwner === expectedOwner);
  },
};
