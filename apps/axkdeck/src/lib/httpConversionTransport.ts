import type { ConversionTransport } from './conversions';
import type { ConvertWithMossTransport } from './convertWithMoss';
import type { AxklibHttpApiClient } from './httpApiClient';
import { HttpConversions } from './httpConversions';
import { HttpConvertWithMossOperations } from './httpConvertWithMossOperations';
import type { HttpImageSessions } from './httpImageSessions';
import type { HttpJobController } from './httpJobController';
import { HttpPackageOperations } from './httpPackageOperations';
import { HttpPackageTransport } from './httpPackageTransport';

export class HttpConversionTransport
    extends HttpPackageTransport
    implements ConversionTransport, ConvertWithMossTransport
{
    private readonly conversions: HttpConversions;
    private readonly convertWithMoss: HttpConvertWithMossOperations;
    protected constructor(client: AxklibHttpApiClient, jobs: HttpJobController, sessions: HttpImageSessions) {
        super(sessions, new HttpPackageOperations(client, jobs, sessions));
        this.conversions = new HttpConversions(client, jobs, sessions);
        this.convertWithMoss = new HttpConvertWithMossOperations(client, jobs, sessions);
    }
    resolveCompanionSources: ConversionTransport['resolveCompanionSources'] = (...args) =>
        this.conversions.resolveCompanionSources(...args);
    conversionProfiles: ConversionTransport['conversionProfiles'] = () => this.conversions.conversionProfiles();
    inspectConversion: ConversionTransport['inspectConversion'] = (...args) =>
        this.conversions.inspectConversion(...args);
    readConversionDownload: ConversionTransport['readConversionDownload'] = (...args) =>
        this.conversions.readConversionDownload(...args);
    prepareConversion: ConversionTransport['prepareConversion'] = (...args) =>
        this.conversions.prepareConversion(...args);
    conversionPlan: ConversionTransport['conversionPlan'] = (...args) => this.conversions.conversionPlan(...args);
    releaseConversion: ConversionTransport['releaseConversion'] = (...args) =>
        this.conversions.releaseConversion(...args);
    executeConversion: ConversionTransport['executeConversion'] = (...args) =>
        this.conversions.executeConversion(...args);
    conversionExecution: ConversionTransport['conversionExecution'] = (...args) =>
        this.conversions.conversionExecution(...args);
    convertWithMossSettings: ConvertWithMossTransport['convertWithMossSettings'] = () =>
        this.convertWithMoss.settings();
    updateConvertWithMossSettings: ConvertWithMossTransport['updateConvertWithMossSettings'] = (input) =>
        this.convertWithMoss.updateSettings(input);
    refreshConvertWithMossSettings: ConvertWithMossTransport['refreshConvertWithMossSettings'] = () =>
        this.convertWithMoss.refreshSettings();
    startConvertWithMossImport: ConvertWithMossTransport['startConvertWithMossImport'] = (request) =>
        this.convertWithMoss.startImport(request);
    releaseConvertWithMossStagedImport: ConvertWithMossTransport['releaseConvertWithMossStagedImport'] = (
        stagedImportId,
    ) => this.convertWithMoss.releaseStagedImport(stagedImportId);
    startImageConvertWithMossExport: ConvertWithMossTransport['startImageConvertWithMossExport'] = (...args) =>
        this.convertWithMoss.startImageExport(...args);
    adoptServerJob: ConvertWithMossTransport['adoptServerJob'] = (serverJobId, operationId) =>
        this.convertWithMoss.adoptServerJob(serverJobId, operationId);
}
